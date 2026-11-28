"""Admin authentication helpers: password check, CSRF tokens."""
import hmac
import secrets
from functools import wraps

from flask import abort, current_app, redirect, request, session, url_for
from werkzeug.security import check_password_hash

# Verified against when the username is wrong so timing doesn't reveal valid usernames.
_DUMMY_HASH = "scrypt:32768:8:1$dummy$" + "0" * 128


def admin_enabled():
    return bool(current_app.config["ADMIN_PASSWORD_HASH"])


def check_credentials(username, password):
    cfg = current_app.config
    ok_user = hmac.compare_digest((username or "").encode(), cfg["ADMIN_USERNAME"].encode())
    stored = cfg["ADMIN_PASSWORD_HASH"] or _DUMMY_HASH
    try:
        ok_pw = check_password_hash(stored, password or "")
    except Exception:
        ok_pw = False
    return bool(ok_user and ok_pw and cfg["ADMIN_PASSWORD_HASH"])


def csrf_token():
    tok = session.get("_csrf")
    if not tok:
        tok = session["_csrf"] = secrets.token_urlsafe(32)
    return tok


def verify_csrf():
    sent = request.form.get("_csrf", "")
    if not sent or not hmac.compare_digest(sent, session.get("_csrf", "")):
        abort(400, "Invalid or missing CSRF token.")


def admin_required(view):
    @wraps(view)
    def wrapped(*a, **kw):
        if not session.get("admin"):
            return redirect(url_for("admin.login", next=request.path))
        if request.method == "POST":
            verify_csrf()
        return view(*a, **kw)
    return wrapped
