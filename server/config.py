"""Configuration. Every value comes from the environment (see .env.example)."""
import os
import secrets


def _bool(name, default):
    return os.environ.get(name, str(default)).strip().lower() in ("1", "true", "yes", "on")


class Config:
    def __init__(self):
        self.SECRET_KEY = os.environ.get("SECRET_KEY") or secrets.token_hex(32)
        self.SECRET_KEY_GENERATED = not os.environ.get("SECRET_KEY")
        self.ADMIN_USERNAME = os.environ.get("ADMIN_USERNAME", "admin")
        self.ADMIN_PASSWORD_HASH = os.environ.get("ADMIN_PASSWORD_HASH", "")
        self.SITE_URL = os.environ.get("SITE_URL", "http://localhost:5000").rstrip("/")
        self.REPOSITORY_NAME = os.environ.get("REPOSITORY_NAME", "Open Patch Community Repository")
        self.REPOSITORY_MAINTAINER = os.environ.get("REPOSITORY_MAINTAINER", "Open Patch contributors")
        self.REPOSITORY_DESCRIPTION = os.environ.get(
            "REPOSITORY_DESCRIPTION", "Community-maintained PS4 patch catalog")
        origins = os.environ.get("CORS_ORIGINS", "*")
        self.CORS_ORIGINS = "*" if origins.strip() == "*" else [o.strip() for o in origins.split(",") if o.strip()]
        self.DATABASE_PATH = os.environ.get("DATABASE_PATH", os.path.join("instance", "openpatch.sqlite3"))
        self.SESSION_COOKIE_SECURE = _bool("SESSION_COOKIE_SECURE", False)
        self.SESSION_COOKIE_HTTPONLY = True
        self.SESSION_COOKIE_SAMESITE = "Lax"
        self.ALLOW_PRIVATE_URLS = _bool("ALLOW_PRIVATE_URLS", False)
        self.URL_RESOLVE_CHECK = _bool("URL_RESOLVE_CHECK", True)
        self.ENABLE_LOCAL_FILES = _bool("ENABLE_LOCAL_FILES", False)
        self.LOCAL_FILES_DIR = os.environ.get("LOCAL_FILES_DIR", os.path.join("instance", "files"))
        self.ENABLE_WIKIPEDIA = _bool("ENABLE_WIKIPEDIA", True)
        self.WIKIPEDIA_USER_AGENT = os.environ.get(
            "WIKIPEDIA_USER_AGENT", "OpenPatch/1.0 (self-hosted; set WIKIPEDIA_USER_AGENT)")
        self.RATELIMIT_STORAGE_URI = os.environ.get("RATELIMIT_STORAGE_URI", "memory://")
        self.API_DEFAULT_LIMIT = os.environ.get("API_DEFAULT_LIMIT", "300 per minute")
        self.LOGIN_LIMIT = os.environ.get("LOGIN_LIMIT", "5 per minute")
        self.MAX_PAGE_SIZE = 100
        self.MAX_CONTENT_LENGTH = 2 * 1024 * 1024   # request bodies (imports) capped at 2 MB
        self.MAX_PATCH_SIZE = 200 * 1024 ** 3        # sanity limit for a single declared package size
        self.JSON_SORT_KEYS = False
