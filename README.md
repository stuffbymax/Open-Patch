# Open Patch

A decentralized patch catalog and update manager for PlayStation 4 homebrew.

* **`ps4-client/`** is the console app: browse games, see which installed games have updates, download with resume and checksums, and install only after your confirmation.
* **`server/`** is the default website and API (Flask, SQLite). It is just one repository among many.
* **Repositories** are plain JSON files. Host one on GitHub Pages, any web server or with this software. See `docs/repository-format.md`.

Open Patch stores links, never packages. Downloads go straight from whoever hosts them. You are responsible for only listing and installing content you have the right to use.

| Doc | Content |
|---|---|
| `docs/repository-format.md` | The JSON schema, field by field |
| `docs/api.md` | REST API |
| `docs/self-hosting.md` | Run the server, configure it, deploy it, run a static repository |
| `docs/architecture.md` | Design, security decisions, **what was verified and what was not** |
| `ps4-client/README.md` | Building the `.pkg`, installing, using, developer mode |

## Quick start

Server:

```
cd server
python3 -m venv .venv && . .venv/bin/activate
pip install -r requirements.txt
export ENABLE_LOCAL_FILES=true ALLOW_PRIVATE_URLS=true URL_RESOLVE_CHECK=false SITE_URL=http://127.0.0.1:5000
python manage.py seed-dev        # fictional sample catalog and dummy files
python run.py
python -m pytest                 # 60 tests
```

Add `http://<your computer>:5000/api/v1/repository.json` in the console app to try it. The dummy packages contain no game data.

Console app:

```
cd ps4-client
make -f Makefile.host test      # logic tests on your computer
export OO_PS4_TOOLCHAIN=...     # then: make     (see ps4-client/README.md)
```

A prebuilt package is included in the release bundle as `IV0000-OPAT00001_00-OPENPATCH0000001.pkg`.

## Status

The server and all portable client logic are tested. The console-specific layer compiles and packages but **has not been run on a PlayStation 4**. Read the table in `docs/architecture.md` before relying on it.

## Deployment

The default site is intended for `https://openpatch.zdislav.dpdns.org`. Set `SITE_URL` to your own domain. See `docs/self-hosting.md` and `deploy/`.

## License

MIT for Open Patch itself (`LICENSE`). Third-party parts keep their licenses: IBM Plex Sans (SIL OFL, `ps4-client/assets/fonts/OFL.txt`), stb_image (public domain), OpenOrbis sample code (GPL-3.0).
