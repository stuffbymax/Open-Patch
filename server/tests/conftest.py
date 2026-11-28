import os
import sys

import pytest
from werkzeug.security import generate_password_hash

sys.path.insert(0, os.path.dirname(os.path.dirname(__file__)))
from app import create_app  # noqa: E402

PASSWORD = "correct horse battery"


@pytest.fixture(autouse=True)
def _reset_limiter():
    from app.extensions import limiter

    def reset():
        try:
            limiter.reset()
        except Exception:      # limiter not initialised yet
            pass
    reset()
    yield
    reset()


@pytest.fixture
def app(tmp_path):
    app = create_app({
        "TESTING": True, "DATABASE_PATH": str(tmp_path / "t.sqlite3"),
        "SECRET_KEY": "test", "ADMIN_USERNAME": "admin",
        "ADMIN_PASSWORD_HASH": generate_password_hash(PASSWORD),
        "URL_RESOLVE_CHECK": False, "ALLOW_PRIVATE_URLS": False,
        "LOCAL_FILES_DIR": str(tmp_path / "files"), "ENABLE_LOCAL_FILES": True,
        "RATELIMIT_ENABLED": False, "SITE_URL": "https://repo.test",
    })
    return app


@pytest.fixture
def client(app):
    return app.test_client()


SAMPLE = {
    "schema_version": 1,
    "games": [
        {"title": "Example Game", "title_id": "CUSA00000",
         "patches": [
             {"version": "1.01", "filename": "example_patch.pkg", "size": 1234,
              "url": "https://example.com/dl/example_patch.pkg", "sha256": "a" * 64,
              "mirrors": ["https://mirror.example.org/example_patch.pkg"], "required_base_version": "1.00"},
             {"version": "1.02", "filename": "example_patch2.pkg", "url": "https://example.com/dl/p2.pkg"}]},
        {"title": "Other Title", "title_id": "CUSA00001", "patches": []},
    ],
}


@pytest.fixture
def seeded(app):
    from app.db import get_db
    from app.services import repository as repo
    with app.app_context():
        clean, errors = repo.validate_document(SAMPLE, app.config)
        assert not errors, errors
        repo.upsert_games(get_db(), clean)
    return app
