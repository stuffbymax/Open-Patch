# Self-hosting guide

You can run the full website, or just publish a static `repository.json`. Both work in the app exactly the same.

## Option A: static repository (easiest)

1. Write a [repository file](/docs/repository-format).
2. Host it on GitHub Pages or any web server.
3. Add its URL in the app. Done. No server software required.

## Option B: run the Open Patch server

Requirements: Python 3.10 or newer.

```
cd server
python3 -m venv .venv && . .venv/bin/activate
pip install -r requirements.txt
cp .env.example .env     # then edit it
python manage.py hash-password    # paste the output into ADMIN_PASSWORD_HASH
python manage.py init-db
python run.py                     # http://127.0.0.1:5000
```

Load the sample catalog (fictional titles and dummy files) for local testing:

```
ENABLE_LOCAL_FILES=true ALLOW_PRIVATE_URLS=true SITE_URL=http://192.168.1.50:5000 python manage.py seed-dev
```

Environment variables are read from the process environment, so use `set -a; . ./.env; set +a` or your service manager's `EnvironmentFile=`.

### Configuration

| Variable | Purpose |
|---|---|
| `SECRET_KEY` | Signs admin sessions. Required in production. Use a long random value. |
| `ADMIN_USERNAME`, `ADMIN_PASSWORD_HASH` | Maintainer login. If the hash is empty the admin area is disabled. |
| `SITE_URL` | Public base URL, written into `repository.json`. |
| `CORS_ORIGINS` | `*` or a comma-separated allow-list for `/api/*`. Restrict this in production if only your own sites need browser access. The console app is not a browser and is unaffected. |
| `SESSION_COOKIE_SECURE` | Set to `true` behind HTTPS. |
| `TRUST_PROXY` | Set to `true` behind one reverse proxy so client IPs and HTTPS are detected for rate limiting. |
| `ALLOW_PRIVATE_URLS`, `URL_RESOLVE_CHECK` | SSRF protection for catalog URLs. Leave at `false` and `true` in production. |
| `ENABLE_LOCAL_FILES` | Serve `instance/files` at `/files/`. For development or tiny hosts only. |
| `RATELIMIT_STORAGE_URI` | `memory://` or a Redis URI when running several workers. |
| `DATABASE_PATH` | SQLite file location. Back this file up. |

### Production with gunicorn and nginx

```
pip install gunicorn
gunicorn -w 2 -b 127.0.0.1:8000 run:app
```

```
server {
    listen 443 ssl;
    server_name openpatch.example.org;
    # ssl_certificate ... (for example from certbot)
    location / {
        proxy_pass http://127.0.0.1:8000;
        proxy_set_header Host $host;
        proxy_set_header X-Forwarded-For $remote_addr;
        proxy_set_header X-Forwarded-Proto $scheme;
    }
}
```

Set `TRUST_PROXY=true`, `SESSION_COOKIE_SECURE=true` and `SITE_URL=https://openpatch.example.org`.

### Custom domain

Point an A or AAAA record (or a CNAME) at your server, obtain a TLS certificate (certbot or your CDN) and set `SITE_URL`. The PS4 app verifies TLS certificates by default, so use a certificate from a public authority.

### Importing, exporting and backups

```
python manage.py import examples/repository.json
python manage.py export backup.json
```

Importing validates every entry and prints each problem. Back up the SQLite file and `backup.json` regularly. The exported file is itself a valid repository you can host statically.

### Where the packages live

Open Patch stores links, not files. Host packages on your own server, object storage, a CDN or a community mirror, and list extra locations in `mirrors`. Always provide `sha256` so the app can verify downloads.

### Security checklist

- Strong `SECRET_KEY` and admin password, served over HTTPS.
- Keep `.env` and the SQLite file out of your web root.
- Keep `ALLOW_PRIVATE_URLS=false`.
- Review what you list. You are responsible for the content of your repository.

### Artwork

Cover lookups use the Wikipedia API. Only images with a verifiably free license are applied automatically, because most game box art on Wikipedia is non-free and cannot be reused elsewhere. Without artwork the site and app show a generated placeholder. You may set your own cover URL if you have the rights.

### Offline imports

URL validation resolves host names to block private addresses. When importing on a machine without internet access, run the command with `URL_RESOLVE_CHECK=false`.

### Deployment files

The `deploy/` folder has a hardened systemd unit, an nginx site and an environment file with placeholders. `server/Dockerfile` builds a container (from the repository root: `docker build -f server/Dockerfile -t openpatch .`, with a volume at `/app/server/instance`). To publish on `https://openpatch.zdislav.dpdns.org` set `SITE_URL` to that address and point the domain at your server.
