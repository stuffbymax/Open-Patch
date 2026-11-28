import logging
import os

from flask import Flask, jsonify, request
from flask_cors import CORS
from werkzeug.exceptions import HTTPException
from werkzeug.middleware.proxy_fix import ProxyFix

from config import Config
from . import db as database
from .extensions import limiter


def create_app(overrides=None):
    app = Flask(__name__, instance_relative_config=False)
    cfg = Config()
    app.config.from_mapping({k: v for k, v in vars(cfg).items()})
    if overrides:
        app.config.update(overrides)

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    if app.config.get("SECRET_KEY_GENERATED") and not app.testing:
        app.logger.warning("SECRET_KEY not set: using a random key; admin sessions reset on restart.")
    if os.environ.get("TRUST_PROXY", "false").lower() == "true":
        app.wsgi_app = ProxyFix(app.wsgi_app, x_for=1, x_proto=1, x_host=1)

    database.init_app(app)
    limiter.init_app(app)
    # Public read-only API: GET/HEAD/OPTIONS only, restricted by CORS_ORIGINS.
    CORS(app, resources={r"/api/*": {"origins": app.config["CORS_ORIGINS"]}},
         methods=["GET", "HEAD", "OPTIONS"], supports_credentials=False, send_wildcard=True, max_age=3600)

    from .routes import admin, api, web
    app.register_blueprint(api.bp)
    app.register_blueprint(web.bp)
    app.register_blueprint(admin.bp)

    from .services.security import csrf_token

    @app.context_processor
    def inject():
        return {"csrf_token": csrf_token, "site_url": app.config["SITE_URL"],
                "repo_name": app.config["REPOSITORY_NAME"]}

    @app.after_request
    def headers(resp):
        resp.headers.setdefault("X-Content-Type-Options", "nosniff")
        resp.headers.setdefault("X-Frame-Options", "DENY")
        resp.headers.setdefault("Referrer-Policy", "same-origin")
        if not request.path.startswith("/api/"):
            resp.headers.setdefault(
                "Content-Security-Policy",
                "default-src 'self'; img-src 'self' data: https:; style-src 'self' 'unsafe-inline'; script-src 'self'; "
                "frame-ancestors 'none'; base-uri 'none'; form-action 'self'")
        return resp

    @app.errorhandler(HTTPException)
    def http_error(e):
        if request.path.startswith("/api/"):
            return jsonify(error={"code": e.code, "name": e.name.lower().replace(" ", "_"),
                                  "message": e.description}), e.code
        from flask import render_template
        return render_template("error.html", error=e), e.code

    @app.errorhandler(Exception)
    def unhandled(e):
        app.logger.exception("Unhandled error on %s", request.path)   # details stay in the log only
        if request.path.startswith("/api/"):
            return jsonify(error={"code": 500, "name": "internal_server_error",
                                  "message": "Internal server error."}), 500
        from flask import render_template
        return render_template("error.html", error=type("E", (), {"code": 500, "name": "Server error",
                                                                  "description": "Something went wrong."})()), 500

    return app
