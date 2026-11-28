# API documentation

Base URL: your deployment, for example `https://openpatch.zdislav.dpdns.org`. All endpoints are versioned under `/api/v1`, public, read-only and need no authentication. Responses are JSON. The API sends CORS headers for the origins in `CORS_ORIGINS`.

## Errors

Errors always use the same shape and an appropriate HTTP status:

```json
{"error": {"code": 400, "name": "bad_request", "message": "page must be >= 1 and per_page between 1 and 100."}}
```

Rate limiting returns `429` (limit set by `API_DEFAULT_LIMIT`, default 300 per minute per client).

## Endpoints

| Method and path | Description |
|---|---|
| `GET /api/v1/repository.json` | The whole catalog in the [repository format](/docs/repository-format). This is the URL to add in the console app. |
| `GET /api/v1/games` | Paginated games. Query: `page` (default 1), `per_page` (default 24, max 100), `q` (optional filter). |
| `GET /api/v1/games/<title_id>` | One game with all patches. Title ID is case-insensitive. |
| `GET /api/v1/games/<title_id>/patches` | Patches for one game, newest first. |
| `GET /api/v1/patches/<patch_id>` | One patch including mirrors. |
| `GET /api/v1/search?q=<query>` | Search by title or title ID. Same pagination. `q` is required, max 100 characters. |
| `GET /api/v1/health` | `{"status": "ok", "api_version": 1, "schema_version": 1}` |

## Paginated response

```json
{"items": [{"title": "Neon Harbor", "title_id": "CUSA90001", "patch_count": 3, "latest_version": "1.03"}],
 "page": 1, "per_page": 24, "total": 4, "pages": 1}
```

`latest_version` is the most recently added patch, not necessarily the highest version number.

## Downloads

The API returns download URLs only. Files are never proxied through this server; clients fetch them directly from `url` and fall back to `mirrors`.

## Maintainer interface

Catalog management lives under `/admin` (session login with CSRF protection and rate limiting), not in the public API. See the self-hosting guide for creating the maintainer password hash.
