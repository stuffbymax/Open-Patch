import re
from conftest import PASSWORD


def csrf(client, path="/admin/login"):
    html = client.get(path).get_data(as_text=True)
    return re.search(r'name="_csrf" value="([^"]+)"', html).group(1)


def login(client, password=PASSWORD):
    return client.post("/admin/login", data={"_csrf": csrf(client), "username": "admin", "password": password})


def test_public_pages(seeded):
    c = seeded.test_client()
    for path in ("/", "/games", "/games?q=example", "/games/CUSA00000", "/repository",
                 "/docs/api", "/docs/repository-format", "/docs/self-hosting", "/cover/CUSA00000.svg"):
        assert c.get(path).status_code == 200, path
    assert c.get("/games/CUSA12345").status_code == 404
    assert c.get("/docs/../../etc/passwd").status_code == 404


def test_xss_escaped(seeded):
    from app.db import get_db
    with seeded.app_context():
        get_db().execute("UPDATE games SET title=? WHERE title_id='CUSA00000'", ("<script>alert(1)</script>",))
        get_db().commit()
    html = seeded.test_client().get("/games").get_data(as_text=True)
    assert "<script>alert(1)" not in html and "&lt;script&gt;" in html


def test_security_headers(seeded):
    r = seeded.test_client().get("/")
    assert "frame-ancestors 'none'" in r.headers["Content-Security-Policy"] and r.headers["X-Content-Type-Options"] == "nosniff"


def test_admin_requires_login(seeded):
    c = seeded.test_client()
    assert c.get("/admin/").status_code == 302
    assert c.post("/admin/games/new", data={}).status_code == 302


def test_login_and_wrong_password(seeded):
    c = seeded.test_client()
    assert login(c, "nope").status_code == 200
    assert c.get("/admin/").status_code == 302
    assert login(c).status_code == 302
    assert c.get("/admin/").status_code == 200


def test_csrf_enforced(seeded):
    c = seeded.test_client()
    login(c)
    assert c.post("/admin/games/new", data={"title_id": "CUSA00009", "title": "X"}).status_code == 400


def test_admin_crud(seeded):
    c = seeded.test_client()
    login(c)
    tok = csrf(c, "/admin/")
    r = c.post("/admin/games/new", data={"_csrf": tok, "title_id": "cusa00009", "title": "Brand New"})
    assert r.status_code == 302
    tok = csrf(c, "/admin/games/CUSA00009")
    r = c.post("/admin/games/CUSA00009/patches", data={
        "_csrf": tok, "version": "1.00", "filename": "new.pkg", "url": "https://example.com/new.pkg",
        "mirrors": "https://m.example.com/new.pkg"}, follow_redirects=True)
    assert b"Patch 1.00 saved" in r.data
    assert c.get("/api/v1/games/CUSA00009/patches").json["patches"][0]["mirrors"] == ["https://m.example.com/new.pkg"]
    bad = c.post("/admin/games/CUSA00009/patches", data={
        "_csrf": tok, "version": "1.01", "filename": "../x.pkg", "url": "https://example.com/x"}, follow_redirects=True)
    assert b"Filename must be" in bad.data
    ssrf = c.post("/admin/games/CUSA00009/patches", data={
        "_csrf": tok, "version": "1.02", "filename": "x.pkg", "url": "http://169.254.169.254/"}, follow_redirects=True)
    assert b"private or reserved" in ssrf.data
    c.post("/admin/games/CUSA00009/delete", data={"_csrf": tok})
    assert c.get("/api/v1/games/CUSA00009").status_code == 404


def test_admin_import(seeded):
    c = seeded.test_client()
    login(c)
    tok = csrf(c, "/admin/")
    good = '{"schema_version":1,"games":[{"title":"Imp","title_id":"CUSA00077","patches":[]}]}'
    r = c.post("/admin/import", data={"_csrf": tok, "json": good}, follow_redirects=True)
    assert b"Imported 1 games" in r.data
    r = c.post("/admin/import", data={"_csrf": tok, "json": "{nope"}, follow_redirects=True)
    assert b"not valid JSON" in r.data


def test_admin_disabled_without_hash(tmp_path):
    from app import create_app
    app = create_app({"TESTING": True, "DATABASE_PATH": str(tmp_path / "d.db"), "ADMIN_PASSWORD_HASH": "",
                      "RATELIMIT_ENABLED": False})
    assert app.test_client().get("/admin/login").status_code == 503


def test_login_rate_limited(tmp_path):
    from app import create_app
    from werkzeug.security import generate_password_hash
    app = create_app({"TESTING": True, "DATABASE_PATH": str(tmp_path / "l.db"), "ADMIN_PASSWORD_HASH": generate_password_hash("x" * 12),
                      "LOGIN_LIMIT": "3 per minute", "RATELIMIT_ENABLED": True, "SECRET_KEY": "k"})
    c = app.test_client()
    codes = [c.post("/admin/login", data={"_csrf": csrf(c), "username": "a", "password": "b"}).status_code for _ in range(6)]
    assert 429 in codes


def test_local_files_serving_and_traversal(seeded, tmp_path):
    import os
    d = tmp_path / "files"; d.mkdir()
    (d / "a.pkg").write_bytes(b"0123456789")
    (tmp_path / "secret.txt").write_text("secret")
    c = seeded.test_client()
    assert c.get("/files/a.pkg").data == b"0123456789"
    r = c.get("/files/a.pkg", headers={"Range": "bytes=2-4"})
    assert r.status_code == 206 and r.data == b"234"
    for p in ("/files/../secret.txt", "/files/%2e%2e/secret.txt", "/files/..%2fsecret.txt"):
        assert c.get(p).status_code == 404
