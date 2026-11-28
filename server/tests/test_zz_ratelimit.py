"""Runs last: the limiter keeps module-level state, so a tiny limit here must not leak into other tests."""


def test_rate_limit(tmp_path):
    from app import create_app
    app = create_app({"TESTING": True, "DATABASE_PATH": str(tmp_path / "r.db"), "API_DEFAULT_LIMIT": "3 per minute",
                      "RATELIMIT_ENABLED": True})
    c = app.test_client()
    codes = [c.get("/api/v1/health").status_code for _ in range(5)]
    assert 429 in codes
