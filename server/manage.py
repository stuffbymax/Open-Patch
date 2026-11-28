"""Maintenance commands.

  python manage.py hash-password          print a hash for ADMIN_PASSWORD_HASH
  python manage.py init-db                create the SQLite schema
  python manage.py import FILE.json       validate and import a repository file
  python manage.py export OUT.json        write the current catalog as repository JSON
  python manage.py seed-dev               create dummy files + sample catalog for local testing
"""
import getpass
import hashlib
import json
import os
import sys

from werkzeug.security import generate_password_hash

from app import create_app
from app.db import get_db
from app.services import repository as repo


def seed_dev(app):
    """Dummy packages carry the PS4 PKG magic (0x7F 'CNT') but no real content."""
    files_dir = app.config["LOCAL_FILES_DIR"]
    os.makedirs(files_dir, exist_ok=True)
    base = app.config["SITE_URL"]
    games = []
    spec = [("Neon Harbor", "CUSA90001", ["1.01", "1.02", "1.03"]),
            ("Paper Kingdoms", "CUSA90002", ["1.05"]),
            ("Orbit Drifters", "CUSA90003", ["1.10", "1.11"]),
            ("Lantern Valley", "CUSA90004", [])]
    for title, tid, versions in spec:
        patches = []
        for ver in versions:
            name = "%s_patch_%s.pkg" % (tid.lower(), ver.replace(".", "_"))
            blob = b"\x7fCNT" + hashlib.sha256((tid + ver).encode()).digest() * 2048  # ~64 KB
            with open(os.path.join(files_dir, name), "wb") as f:
                f.write(blob)
            patches.append({"version": ver, "filename": name, "size": len(blob),
                            "url": "%s/files/%s" % (base, name),
                            "sha256": hashlib.sha256(blob).hexdigest(),
                            "required_base_version": "1.00",
                            "notes": "Sample package for development. Contains no game data."})
        games.append({"title": title, "title_id": tid, "description": "Fictional sample title for development.",
                      "patches": patches})
    doc = {"schema_version": 1, "games": games}
    app.config["ALLOW_PRIVATE_URLS"] = True
    clean, errors = repo.validate_document(doc, app.config)
    assert not errors, errors
    with app.app_context():
        print("Seeded %d games, %d patches." % repo.upsert_games(get_db(), clean))


def main(argv):
    if len(argv) < 2:
        print(__doc__); return 1
    cmd = argv[1]
    if cmd == "hash-password":
        pw = getpass.getpass("New admin password: ")
        if len(pw) < 12:
            print("Use at least 12 characters."); return 1
        if pw != getpass.getpass("Repeat: "):
            print("Passwords differ."); return 1
        print(generate_password_hash(pw)); return 0
    app = create_app()
    with app.app_context():
        if cmd == "init-db":
            print("Database ready at", app.config["DATABASE_PATH"])
        elif cmd == "import" and len(argv) == 3:
            with open(argv[2], encoding="utf-8") as f:
                doc = json.load(f)
            clean, errors = repo.validate_document(doc, app.config)
            for e in errors:
                print("ERROR:", e)
            if errors:
                return 1
            print("Imported %d games, %d patches." % repo.upsert_games(get_db(), clean))
        elif cmd == "export" and len(argv) == 3:
            with open(argv[2], "w", encoding="utf-8") as f:
                json.dump(repo.build_document(get_db(), app.config), f, indent=2)
            print("Wrote", argv[2])
        elif cmd == "seed-dev":
            seed_dev(app)
        else:
            print(__doc__); return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
