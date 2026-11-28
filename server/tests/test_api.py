def test_health(client):
    r = client.get("/api/v1/health")
    assert r.status_code == 200 and r.json["status"] == "ok"


def test_repository_json(seeded):
    r = seeded.test_client().get("/api/v1/repository.json")
    assert r.status_code == 200 and r.json["schema_version"] == 1 and len(r.json["games"]) == 2
    assert "secret" not in r.get_data(as_text=True).lower()


def test_games_pagination_and_search(seeded):
    c = seeded.test_client()
    r = c.get("/api/v1/games?per_page=1&page=2").json
    assert r["total"] == 2 and r["pages"] == 2 and len(r["items"]) == 1
    assert c.get("/api/v1/games?q=other").json["total"] == 1
    assert c.get("/api/v1/search?q=CUSA0000").json["total"] == 2
    assert c.get("/api/v1/search?q=%25").json["total"] == 0     # wildcard is escaped


def test_validation_errors_are_json(seeded):
    c = seeded.test_client()
    for url in ("/api/v1/games?page=0", "/api/v1/games?per_page=1000", "/api/v1/games?page=x", "/api/v1/search"):
        r = c.get(url)
        assert r.status_code == 400 and r.json["error"]["code"] == 400


def test_game_and_patch_endpoints(seeded):
    c = seeded.test_client()
    g = c.get("/api/v1/games/cusa00000")
    assert g.status_code == 200 and g.json["title"] == "Example Game"
    pats = c.get("/api/v1/games/CUSA00000/patches").json["patches"]
    assert len(pats) == 2
    one = c.get("/api/v1/patches/%d" % pats[0]["id"])
    assert one.status_code == 200 and one.json["title_id"] == "CUSA00000"
    assert c.get("/api/v1/games/CUSA99999").status_code == 404
    assert c.get("/api/v1/games/not-an-id").status_code == 400
    assert c.get("/api/v1/patches/9999").status_code == 404
    assert c.get("/api/v1/patches/abc").status_code == 404


def test_cors_headers(seeded):
    r = seeded.test_client().get("/api/v1/health", headers={"Origin": "https://x.example"})
    assert r.headers["Access-Control-Allow-Origin"] == "*"


def test_cors_restricted(tmp_path):
    from app import create_app
    app = create_app({"TESTING": True, "DATABASE_PATH": str(tmp_path / "c.db"), "CORS_ORIGINS": ["https://ok.example"],
                      "RATELIMIT_ENABLED": False})
    c = app.test_client()
    assert c.get("/api/v1/health", headers={"Origin": "https://ok.example"}).headers.get("Access-Control-Allow-Origin") == "https://ok.example"
    assert "Access-Control-Allow-Origin" not in c.get("/api/v1/health", headers={"Origin": "https://evil.example"}).headers


def test_api_is_read_only(seeded):
    assert seeded.test_client().post("/api/v1/games").status_code == 405


def test_no_internal_error_leak(seeded, monkeypatch):
    import app.routes.api as api
    monkeypatch.setattr(api.repo, "build_document", lambda *a: 1 / 0)
    seeded.config["PROPAGATE_EXCEPTIONS"] = False
    r = seeded.test_client().get("/api/v1/repository.json")
    assert r.status_code == 500 and "division" not in r.get_data(as_text=True)
