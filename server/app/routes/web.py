import hashlib
import os
import re

from flask import Blueprint, Response, abort, current_app, render_template, request, send_from_directory

from ..db import get_db
from ..services import markdown, repository as repo
from .api import search_games

bp = Blueprint("web", __name__)
DOCS = {"api": "api.md", "repository-format": "repository-format.md",
        "self-hosting": "self-hosting.md", "architecture": "architecture.md"}
TITLES = {"api": "API documentation", "repository-format": "Repository format",
          "self-hosting": "Self-hosting guide", "architecture": "Architecture"}


def _games_with_latest(db, rows):
    out = []
    for r in rows:
        patches = repo.patches_for_game(db, r["id"])
        out.append({"row": r, "count": len(patches), "latest": patches[0]["version"] if patches else None})
    return out


@bp.get("/")
def home():
    db = get_db()
    totals = {"games": db.execute("SELECT COUNT(*) c FROM games").fetchone()["c"],
              "patches": db.execute("SELECT COUNT(*) c FROM patches").fetchone()["c"]}
    rows, _ = search_games(db, "", 1, 6)
    return render_template("home.html", totals=totals, games=_games_with_latest(db, rows))


@bp.get("/games")
def catalog():
    q = (request.args.get("q") or "").strip()[:100]
    try:
        page = max(1, int(request.args.get("page", 1)))
    except ValueError:
        page = 1
    db = get_db()
    rows, total = search_games(db, q, page, 24)
    pages = max(1, -(-total // 24))
    return render_template("catalog.html", q=q, page=page, pages=pages, total=total,
                           games=_games_with_latest(db, rows))


@bp.get("/games/<title_id>")
def game(title_id):
    db = get_db()
    row = db.execute("SELECT * FROM games WHERE title_id=?", (title_id.upper(),)).fetchone()
    if not row:
        abort(404, "Game not found.")
    return render_template("game.html", g=row, patches=repo.patches_for_game(db, row["id"]))


@bp.get("/repository")
def repository():
    db = get_db()
    doc = repo.build_document(db, current_app.config)
    return render_template("repository.html", doc=doc)


@bp.get("/docs/<slug>")
def docs(slug):
    if slug not in DOCS:
        abort(404)
    path = os.path.join(current_app.root_path, "..", "..", "docs", DOCS[slug])
    try:
        with open(path, encoding="utf-8") as f:
            body = markdown.render(f.read())
    except OSError:
        abort(404)
    return render_template("docs.html", title=TITLES[slug], body=body, slug=slug)


@bp.get("/cover/<title_id>.svg")
def cover(title_id):
    """Generated fallback cover: deterministic colour + initials, no external requests."""
    if not re.match(r"^[A-Za-z0-9]{1,12}$", title_id):
        abort(404)
    db = get_db()
    row = db.execute("SELECT title FROM games WHERE title_id=?", (title_id.upper(),)).fetchone()
    title = row["title"] if row else title_id
    words = re.findall(r"[A-Za-z0-9]+", title)
    initials = "".join(w[0] for w in words[:2]).upper() or "?"
    hue = int(hashlib.sha256(title_id.upper().encode()).hexdigest()[:4], 16) % 360
    svg = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 300 400">'
           '<defs><linearGradient id="g" x1="0" y1="0" x2="1" y2="1">'
           '<stop offset="0" stop-color="hsl(%d,28%%,24%%)"/><stop offset="1" stop-color="hsl(%d,30%%,12%%)"/>'
           '</linearGradient></defs><rect width="300" height="400" fill="url(#g)"/>'
           '<text x="150" y="215" text-anchor="middle" font-family="sans-serif" font-size="96" '
           'font-weight="600" fill="hsl(%d,30%%,70%%)" fill-opacity=".85">%s</text></svg>'
           % (hue, (hue + 30) % 360, hue, initials))
    return Response(svg, mimetype="image/svg+xml", headers={"Cache-Control": "public, max-age=86400"})


@bp.get("/files/<path:filename>")
def local_files(filename):
    """Optional static file host for development/tiny deployments. send_from_directory
    rejects path traversal and supports HTTP Range for resumable downloads."""
    if not current_app.config["ENABLE_LOCAL_FILES"]:
        abort(404)
    directory = os.path.abspath(current_app.config["LOCAL_FILES_DIR"])
    return send_from_directory(directory, filename, as_attachment=True, conditional=True)
