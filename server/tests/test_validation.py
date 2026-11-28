import pytest
from app.services import validation as v


@pytest.mark.parametrize("u", [
    "http://example.com/a.pkg", "https://example.com:8443/x?y=1", "https://203.0.113.9/a.pkg".replace("203.0.113.9", "8.8.8.8")])
def test_url_ok(u):
    assert v.url(u) == u


@pytest.mark.parametrize("u", [
    "ftp://example.com/a", "file:///etc/passwd", "javascript:alert(1)", "//example.com/a", "https://",
    "https://user:pw@example.com/a", "http://localhost/a", "http://127.0.0.1/a", "http://10.0.0.5/a",
    "http://192.168.1.2/a", "http://169.254.169.254/latest/meta-data", "http://[::1]/a", "http://0.0.0.0/",
    "http://foo.internal/a", "https://exa mple.com/a", "https://example.com/a\nHost: evil", "http://example.com:99999/",
    "https://example.com/" + "a" * 3000])
def test_url_rejected(u):
    with pytest.raises(v.ValidationError):
        v.url(u)


def test_url_allow_private_flag():
    assert v.url("http://192.168.1.2/a.pkg", allow_private=True)


def test_url_resolution_blocks_private(monkeypatch):
    import socket
    monkeypatch.setattr(socket, "getaddrinfo", lambda *a, **k: [(2, 1, 6, "", ("10.1.2.3", 80))])
    with pytest.raises(v.ValidationError):
        v.url("http://rebind.example.com/a", resolve=True)
    monkeypatch.setattr(socket, "getaddrinfo", lambda *a, **k: [(2, 1, 6, "", ("93.184.216.34", 80))])
    assert v.url("http://ok.example.com/a", resolve=True)


@pytest.mark.parametrize("name", ["../evil.pkg", "a/b.pkg", "a\\b.pkg", "x.exe", "..pkg", "", ".hidden.pkg", "a" * 300 + ".pkg"])
def test_filename_rejected(name):
    with pytest.raises(v.ValidationError):
        v.filename(name)


def test_filename_ok():
    assert v.filename("UP0001-CUSA00000_00-PATCH (v1.05).pkg")


def test_title_id_normalised_and_checked():
    assert v.title_id(" cusa00000 ") == "CUSA00000"
    for bad in ("CUSA0000", "12345CUSA", "CUSA000001", "../CUSA00000"):
        with pytest.raises(v.ValidationError):
            v.title_id(bad)


def test_versions_and_hash():
    assert v.version("1.05") and v.version("1.2.3")
    for bad in ("1", "v1.0", "1.0; DROP", "1..2"):
        with pytest.raises(v.ValidationError):
            v.version(bad)
    assert v.sha256("") is None and v.sha256("A" * 64) == "a" * 64
    with pytest.raises(v.ValidationError):
        v.sha256("xyz")
