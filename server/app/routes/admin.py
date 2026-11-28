import json
import sqlite3
from datetime import datetime, timezone

from flask import Blueprint, abort, current_app, flash, redirect, render_template, request, session, url_for

from ..db import get_db
from ..extensions import limiter
from ..services import repository as repo
from ..services import security
from ..services import validation as v
from ..services import wikipedia

bp = Blueprint("admin", __name__, url_prefix="/admin")


def _cfg():
    return current_app.config


@bp.route("/login", methods=["GET", "POST"])
@limiter.limit(lambda: current_app.config["LOGIN_LIMIT"], methods=["POST"])
def login():
    if not security.admin_enabled():
        return render_template("admin/login.html", disabled=True), 503
    if request.method == "POST":
        security.verify_csrf()
        if security.check_credentials(request.form.get("username"), request.form.get("password")):
            session.clear()
            session["admin"] = True
            session.permanent = False
            nxt = request.args.get("next", "")
            return redirect(nxt if nxt.startswith("/admin") else url_for("admin.dashboard"))
        current_app.logger.warning("Failed admin login from %s", request.remote_addr)
        flash("Incorrect username or password.", "error")
    return render_template("admin/login.html", disabled=False)


@bp.post("/logout")
@security.admin_required
def logout():
    session.clear()
    return redirect(url_for("web.home"))


@bp.get("/")
@security.admin_required
def dashboard():
    db = get_db()
    games = db.execute("""SELECT g.*, (SELECT COUNT(*) FROM patches p WHERE p.game_id=g.id) AS n
                          FROM games g ORDER BY title COLLATE NOCASE""").fetchall()
    return render_template("admin/dashboard.html", games=games)


@bp.route("/games/new", methods=["GET", "POST"])
@security.admin_required
def game_new():
    if request.method == "POST":
        try:
            g = v.game_fields(request.form, _cfg())
            db = get_db()
            db.execute("INSERT INTO games (title_id, title, description, cover_url, wikipedia_title) VALUES (?,?,?,?,?)",
                       (g["title_id"], g["title"], g["description"], g["cover_url"], g["wikipedia_title"]))
            db.commit()
            flash("Game added.", "ok")
            return redirect(url_for("admin.game_edit", title_id=g["title_id"]))
        except v.ValidationError as e:
            flash(e.message, "error")
        except sqlite3.IntegrityError:
            flash("A game with that title ID already exists.", "error")
    return render_template("admin/game_edit.html", g=None, patches=[], form=request.form)


def _get_game(title_id):
    row = get_db().execute("SELECT * FROM games WHERE title_id=?", (title_id.upper(),)).fetchone()
    if not row:
        abort(404)
    return row


@bp.route("/games/<title_id>", methods=["GET", "POST"])
@security.admin_required
def game_edit(title_id):
    row = _get_game(title_id)
    db = get_db()
    if request.method == "POST":
        try:
            data = dict(request.form, title_id=row["title_id"])
            g = v.game_fields(data, _cfg())
            db.execute("""UPDATE games SET title=?, description=?, cover_url=?, wikipedia_title=?,
                          updated_at=CURRENT_TIMESTAMP WHERE id=?""",
                       (g["title"], g["description"], g["cover_url"], g["wikipedia_title"], row["id"]))
            db.commit()
            flash("Saved.", "ok")
            return redirect(url_for("admin.game_edit", title_id=row["title_id"]))
        except v.ValidationError as e:
            flash(e.message, "error")
    return render_template("admin/game_edit.html", g=row, patches=repo.patches_for_game(db, row["id"]), form=None)


@bp.post("/games/<title_id>/delete")
@security.admin_required
def game_delete(title_id):
    row = _get_game(title_id)
    db = get_db()
    db.execute("DELETE FROM games WHERE id=?", (row["id"],))
    db.commit()
    flash("Game deleted.", "ok")
    return redirect(url_for("admin.dashboard"))


@bp.post("/games/<title_id>/patches")
@security.admin_required
def patch_add(title_id):
    row = _get_game(title_id)
    try:
        p = v.patch_fields(request.form, _cfg())
        db = get_db()
        repo.save_patch(db, row["id"], p)
        db.commit()
        flash("Patch %s saved." % p["version"], "ok")
    except v.ValidationError as e:
        flash(e.message, "error")
    return redirect(url_for("admin.game_edit", title_id=row["title_id"]))


@bp.post("/patches/<int:patch_id>/delete")
@security.admin_required
def patch_delete(patch_id):
    db = get_db()
    row = db.execute("SELECT p.id, g.title_id FROM patches p JOIN games g ON g.id=p.game_id WHERE p.id=?",
                     (patch_id,)).fetchone()
    if not row:
        abort(404)
    db.execute("DELETE FROM patches WHERE id=?", (patch_id,))
    db.commit()
    flash("Patch deleted.", "ok")
    return redirect(url_for("admin.game_edit", title_id=row["title_id"]))


@bp.post("/games/<title_id>/artwork")
@security.admin_required
@limiter.limit("10 per minute")
def artwork(title_id):
    row = _get_game(title_id)
    if not _cfg()["ENABLE_WIKIPEDIA"]:
        flash("Wikipedia lookups are disabled on this server.", "error")
        return redirect(url_for("admin.game_edit", title_id=row["title_id"]))
    page_title = (row["wikipedia_title"] or row["title"])
    db = get_db()
    try:
        res = wikipedia.fetch_cover(page_title, _cfg()["WIKIPEDIA_USER_AGENT"])
    except Exception:
        current_app.logger.exception("Wikipedia lookup failed for %s", row["title_id"])
        flash("Could not reach Wikipedia right now.", "error")
        return redirect(url_for("admin.game_edit", title_id=row["title_id"]))
    now = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    if res.get("usable"):
        db.execute("""UPDATE games SET cover_url=?, cover_source_url=?, cover_attribution=?, cover_license=?,
                      cover_checked_at=? WHERE id=?""",
                   (res["url"], res["source_url"], res["attribution"], res["license"], now, row["id"]))
        flash("Artwork applied (%s)." % res["license"], "ok")
    else:
        db.execute("UPDATE games SET cover_checked_at=? WHERE id=?", (now, row["id"]))
        flash(res.get("reason") or "No usable artwork found. You can paste your own cover URL if you have the rights.", "error")
    db.commit()
    return redirect(url_for("admin.game_edit", title_id=row["title_id"]))


@bp.route("/import", methods=["POST"])
@security.admin_required
def import_repo():
    raw = request.form.get("json", "")
    f = request.files.get("file")
    if f and f.filename:
        raw = f.read(_cfg()["MAX_CONTENT_LENGTH"] + 1).decode("utf-8", "replace")
    try:
        doc = json.loads(raw)
    except ValueError:
        flash("That is not valid JSON.", "error")
        return redirect(url_for("admin.dashboard"))
    clean, errors = repo.validate_document(doc, _cfg())
    if errors:
        for e in errors[:10]:
            flash(e, "error")
        if len(errors) > 10:
            flash("...and %d more problems." % (len(errors) - 10), "error")
        return redirect(url_for("admin.dashboard"))
    g, p = repo.upsert_games(get_db(), clean)
    flash("Imported %d games and %d patches." % (g, p), "ok")
    return redirect(url_for("admin.dashboard"))
