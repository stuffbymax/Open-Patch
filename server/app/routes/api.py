from flask import Blueprint, current_app, jsonify, request, abort

from ..db import get_db
from ..services import repository as repo
from ..services import validation as v

bp = Blueprint("api", __name__, url_prefix="/api/v1")


def _like(q):
    return "%" + q.replace("\\", "\\\\").replace("%", "\\%").replace("_", "\\_") + "%"


def _page_args():
    try:
        page = int(request.args.get("page", 1))
        per_page = int(request.args.get("per_page", 24))
    except ValueError:
        abort(400, "page and per_page must be integers.")
    if page < 1 or per_page < 1 or per_page > current_app.config["MAX_PAGE_SIZE"]:
        abort(400, "page must be >= 1 and per_page between 1 and %d." % current_app.config["MAX_PAGE_SIZE"])
    return page, per_page


def search_games(db, q, page, per_page):
    where, args = "", []
    if q:
        where = "WHERE title LIKE ? ESCAPE '\\' OR title_id LIKE ? ESCAPE '\\'"
        args = [_like(q), _like(q)]
    total = db.execute("SELECT COUNT(*) c FROM games " + where, args).fetchone()["c"]
    rows = db.execute("SELECT * FROM games %s ORDER BY title COLLATE NOCASE LIMIT ? OFFSET ?" % where,
                      args + [per_page, (page - 1) * per_page]).fetchall()
    return rows, total


def _game_summary(db, row):
    patches = repo.patches_for_game(db, row["id"])
    d = repo.game_to_dict(row, [], include_description=False)
    d.pop("patches")
    d["patch_count"] = len(patches)
    d["latest_version"] = patches[0]["version"] if patches else None
    return d


def _envelope(items, page, per_page, total):
    return {"items": items, "page": page, "per_page": per_page, "total": total,
            "pages": max(1, -(-total // per_page))}


def _game_or_404(db, tid):
    try:
        tid = v.title_id(tid)
    except v.ValidationError as e:
        abort(400, e.message)
    row = db.execute("SELECT * FROM games WHERE title_id=?", (tid,)).fetchone()
    if not row:
        abort(404, "Game not found.")
    return row


@bp.get("/health")
def health():
    db = get_db()
    db.execute("SELECT 1").fetchone()
    return jsonify(status="ok", api_version=1, schema_version=repo.SCHEMA_VERSION)


@bp.get("/repository.json")
def repository_json():
    resp = jsonify(repo.build_document(get_db(), current_app.config))
    resp.headers["Cache-Control"] = "public, max-age=300"
    return resp


@bp.get("/games")
def games():
    page, per_page = _page_args()
    q = (request.args.get("q") or "").strip()[:100]
    db = get_db()
    rows, total = search_games(db, q, page, per_page)
    return jsonify(_envelope([_game_summary(db, r) for r in rows], page, per_page, total))


@bp.get("/games/<title_id>")
def game(title_id):
    db = get_db()
    row = _game_or_404(db, title_id)
    return jsonify(repo.game_to_dict(row, repo.patches_for_game(db, row["id"])))


@bp.get("/games/<title_id>/patches")
def game_patches(title_id):
    db = get_db()
    row = _game_or_404(db, title_id)
    return jsonify(title_id=row["title_id"], patches=repo.patches_for_game(db, row["id"]))


@bp.get("/patches/<int:patch_id>")
def patch(patch_id):
    db = get_db()
    row = db.execute("SELECT p.*, g.title_id, g.title FROM patches p JOIN games g ON g.id=p.game_id WHERE p.id=?",
                     (patch_id,)).fetchone()
    if not row:
        abort(404, "Patch not found.")
    d = repo.patch_to_dict(row, repo.mirrors_for(db, patch_id))
    d["title_id"], d["title"] = row["title_id"], row["title"]
    return jsonify(d)


@bp.get("/search")
@bp.get("/search/")
def search():
    q = (request.args.get("q") or "").strip()
    if not q or len(q) > 100:
        abort(400, "Query parameter q is required (max 100 characters).")
    page, per_page = _page_args()
    db = get_db()
    rows, total = search_games(db, q, page, per_page)
    return jsonify(_envelope([_game_summary(db, r) for r in rows], page, per_page, total))
