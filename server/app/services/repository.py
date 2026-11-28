"""Build and validate repository documents (schema_version 1)."""
from datetime import datetime, timezone

from . import validation as v

SCHEMA_VERSION = 1
REPOSITORY_VERSION = "1.0"


def patch_to_dict(row, mirrors):
    d = {
        "id": row["id"],
        "version": row["version"],
        "filename": row["filename"],
        "size": row["size"],
        "url": row["url"],
        "mirrors": mirrors,
        "sha256": row["sha256"],
        "required_base_version": row["required_base_version"],
        "notes": row["notes"] or None,
        "release_date": row["release_date"],
    }
    return {k: val for k, val in d.items() if val not in (None, [], "")}


def game_to_dict(row, patches, include_description=True):
    d = {"title": row["title"], "title_id": row["title_id"]}
    if include_description and row["description"]:
        d["description"] = row["description"]
    if row["cover_url"]:
        d["cover"] = row["cover_url"]
        art = {k: row[c] for k, c in (("source_url", "cover_source_url"),
                                       ("attribution", "cover_attribution"),
                                       ("license", "cover_license")) if row[c]}
        if art:
            d["cover_info"] = art
    d["patches"] = patches
    return d


def mirrors_for(db, patch_id):
    rows = db.execute("SELECT url FROM mirrors WHERE patch_id=? ORDER BY priority, id", (patch_id,)).fetchall()
    return [r["url"] for r in rows]


def patches_for_game(db, game_id):
    rows = db.execute("SELECT * FROM patches WHERE game_id=? ORDER BY id DESC", (game_id,)).fetchall()
    return [patch_to_dict(r, mirrors_for(db, r["id"])) for r in rows]


def build_document(db, cfg):
    games = []
    for g in db.execute("SELECT * FROM games ORDER BY title COLLATE NOCASE").fetchall():
        games.append(game_to_dict(g, patches_for_game(db, g["id"])))
    return {
        "schema_version": SCHEMA_VERSION,
        "repository": {
            "name": cfg["REPOSITORY_NAME"],
            "description": cfg["REPOSITORY_DESCRIPTION"],
            "url": cfg["SITE_URL"] + "/api/v1/repository.json",
            "maintainer": cfg["REPOSITORY_MAINTAINER"],
            "version": REPOSITORY_VERSION,
            "update_interval_seconds": 3600,
            "generated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        },
        "games": games,
    }


def validate_document(doc, cfg):
    """Validate an imported repository document. Returns (clean_games, errors)."""
    errors = []
    if not isinstance(doc, dict):
        return [], ["Document must be a JSON object."]
    sv = doc.get("schema_version")
    if sv != SCHEMA_VERSION:
        errors.append("Unsupported schema_version %r (this server understands %d)." % (sv, SCHEMA_VERSION))
        return [], errors
    games_in = doc.get("games")
    if not isinstance(games_in, list):
        return [], ["'games' must be a list."]
    clean = []
    seen = set()
    for gi, g in enumerate(games_in):
        label = "games[%d]" % gi
        if not isinstance(g, dict):
            errors.append("%s must be an object." % label)
            continue
        try:
            gf = v.game_fields(g, cfg)
            if gf["title_id"] in seen:
                raise v.ValidationError("Duplicate title_id %s." % gf["title_id"], "title_id")
            seen.add(gf["title_id"])
            patches = []
            versions = set()
            for pi, p in enumerate(g.get("patches") or []):
                try:
                    pf = v.patch_fields(p, cfg)
                    if pf["version"] in versions:
                        raise v.ValidationError("Duplicate version %s." % pf["version"], "version")
                    versions.add(pf["version"])
                    patches.append(pf)
                except v.ValidationError as e:
                    errors.append("%s.patches[%d]: %s" % (label, pi, e.message))
            gf["patches"] = patches
            info = g.get("cover_info") or {}
            if isinstance(info, dict):
                gf["cover_info"] = {k: str(info.get(k) or "")[:500] for k in ("source_url", "attribution", "license")}
            clean.append(gf)
        except v.ValidationError as e:
            errors.append("%s: %s" % (label, e.message))
    return clean, errors


def upsert_games(db, clean_games):
    """Insert or update games and replace their patches. Returns (games, patches) counts."""
    n_games = n_patches = 0
    for g in clean_games:
        info = g.get("cover_info") or {}
        db.execute(
            """INSERT INTO games (title_id, title, description, cover_url, cover_source_url,
                                  cover_attribution, cover_license, wikipedia_title)
               VALUES (?,?,?,?,?,?,?,?)
               ON CONFLICT(title_id) DO UPDATE SET title=excluded.title, description=excluded.description,
                 cover_url=COALESCE(excluded.cover_url, games.cover_url),
                 cover_source_url=COALESCE(excluded.cover_source_url, games.cover_source_url),
                 cover_attribution=COALESCE(excluded.cover_attribution, games.cover_attribution),
                 cover_license=COALESCE(excluded.cover_license, games.cover_license),
                 wikipedia_title=COALESCE(excluded.wikipedia_title, games.wikipedia_title),
                 updated_at=CURRENT_TIMESTAMP""",
            (g["title_id"], g["title"], g["description"], g["cover_url"], info.get("source_url") or None,
             info.get("attribution") or None, info.get("license") or None, g["wikipedia_title"]))
        game_id = db.execute("SELECT id FROM games WHERE title_id=?", (g["title_id"],)).fetchone()["id"]
        n_games += 1
        for p in g["patches"]:
            save_patch(db, game_id, p)
            n_patches += 1
    db.commit()
    return n_games, n_patches


def save_patch(db, game_id, p):
    db.execute(
        """INSERT INTO patches (game_id, version, filename, size, url, sha256, required_base_version, notes, release_date)
           VALUES (?,?,?,?,?,?,?,?,?)
           ON CONFLICT(game_id, version) DO UPDATE SET filename=excluded.filename, size=excluded.size,
             url=excluded.url, sha256=excluded.sha256, required_base_version=excluded.required_base_version,
             notes=excluded.notes, release_date=excluded.release_date""",
        (game_id, p["version"], p["filename"], p["size"], p["url"], p["sha256"],
         p["required_base_version"], p["notes"], p["release_date"]))
    pid = db.execute("SELECT id FROM patches WHERE game_id=? AND version=?", (game_id, p["version"])).fetchone()["id"]
    db.execute("DELETE FROM mirrors WHERE patch_id=?", (pid,))
    for i, m in enumerate(p.get("mirrors") or []):
        db.execute("INSERT INTO mirrors (patch_id, url, priority) VALUES (?,?,?)", (pid, m, i))
    return pid
