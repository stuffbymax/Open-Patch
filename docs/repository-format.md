# Repository format

A repository is a single JSON document that can be served from any static host (GitHub Pages, S3, nginx, a USB-attached web server on your LAN, or Open Patch itself). The console app downloads it over HTTP or HTTPS and treats everything in it as **untrusted input**.

## Versioning

The top-level `schema_version` is an integer. This document describes **schema_version 1**. Clients must ignore unknown properties, so newer minor additions never break older apps. A client that does not understand the `schema_version` shows a clear error for that repository and keeps working with the others.

## Document

```json
{
  "schema_version": 1,
  "repository": {
    "name": "Community Open Patch Repository",
    "description": "Community-maintained PS4 patch catalog",
    "url": "https://example.com/repository.json",
    "maintainer": "Example Maintainers",
    "icon": "https://example.com/icon.png",
    "version": "1.0",
    "update_interval_seconds": 3600
  },
  "games": [
    {
      "title": "Example Game",
      "title_id": "CUSA00000",
      "description": "Optional text.",
      "cover": "https://example.com/covers/CUSA00000.png",
      "cover_info": {"source_url": "...", "attribution": "...", "license": "CC BY-SA 4.0"},
      "patches": [
        {
          "version": "1.01",
          "filename": "example_patch.pkg",
          "size": 123456789,
          "url": "https://example.com/downloads/example_patch.pkg",
          "mirrors": ["https://mirror.example.org/example_patch.pkg"],
          "sha256": "64 hex characters",
          "required_base_version": "1.00",
          "notes": "Optional text.",
          "release_date": "2024-01-31"
        }
      ]
    }
  ]
}
```

## Fields

### `repository` (optional but recommended)

| Field | Type | Required | Rules |
|---|---|---|---|
| `name` | string | recommended | Up to 100 characters. Shown in the app. |
| `description` | string | no | Up to 500 characters. |
| `url` | string | no | Canonical URL of this file. Informational. |
| `maintainer` | string | no | Owner or maintainer name. |
| `icon` | string | no | http(s) URL of a PNG or JPEG. |
| `version` | string | no | Your own revision label. |
| `update_interval_seconds` | integer | no | Hint for how often clients should refresh. Clients clamp it to 300 to 604800. |

### `games[]`

| Field | Type | Required | Rules |
|---|---|---|---|
| `title` | string | yes | Up to 200 characters. |
| `title_id` | string | yes | Four capital letters and five digits, for example `CUSA00000`. Unique per repository. |
| `description` | string | no | Up to 4000 characters. |
| `cover` | string | no | http(s) URL of a PNG or JPEG, ideally 3:4 and at most 400 px wide. |
| `cover_info` | object | no | `source_url`, `attribution`, `license`. Provide these whenever the image is not your own. |
| `patches` | array | yes | May be empty. |

### `patches[]`

| Field | Type | Required | Rules |
|---|---|---|---|
| `version` | string | yes | Digits and dots, for example `1.05` or `1.2.3`. Unique per game. |
| `filename` | string | yes | Plain `.pkg` file name. No `/`, `\` or `..`. |
| `url` | string | yes | http(s). No embedded credentials. Private and loopback addresses are rejected by the Open Patch server. |
| `size` | integer | no | Bytes. Used for free-space checks and progress. |
| `sha256` | string | no | 64 hex characters. Without it the app shows an "unverified" warning. |
| `mirrors` | array of strings | no | Up to 10 alternative http(s) URLs for the same file. Tried in order after `url`. |
| `required_base_version` | string | no | Lowest installed game version this patch can be applied to. Without it the app shows "compatibility unknown" and asks for confirmation. |
| `notes` | string | no | Up to 2000 characters. |
| `release_date` | string | no | `YYYY-MM-DD`. |

## Version comparison

Versions are compared as dotted numbers, segment by segment (`1.10` is newer than `1.9`, `01.05` equals `1.05`). The app never assumes the highest number is correct: it uses `required_base_version` where given, and warns when it is absent.

## Publishing on static hosting

1. Save the document as `repository.json`.
2. Upload it anywhere that serves it over HTTP(S). On GitHub Pages, commit it to the published branch.
3. In the app open Repositories, choose Add and enter the URL.

Servers should send `Access-Control-Allow-Origin: *` if browsers (not just the console) should read the file.

## Validation summary

Clients and servers reject entries (not the whole repository) that have an invalid `title_id`, `version`, `filename` or URL, and show a warning with the number of skipped entries.
