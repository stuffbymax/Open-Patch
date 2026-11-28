"""Cover-art lookup through the MediaWiki Action API (never HTML scraping).

Important licensing note: most PS4 box art on Wikipedia is uploaded under a
non-free "fair use" rationale that only covers use on Wikipedia itself. We therefore
only auto-apply artwork whose license metadata says it is free (Creative Commons or
public domain). Anything else is reported back so a maintainer can decide, and the
catalog shows a generated fallback instead.
"""
import re
from html import unescape

import requests

API = "https://en.wikipedia.org/w/api.php"
ALLOWED_IMAGE_HOSTS = ("upload.wikimedia.org",)
FREE_LICENSE_RE = re.compile(r"^(cc[ -]|public domain|pd[ -]|cc0)", re.I)
TAG_RE = re.compile(r"<[^>]+>")
THUMB_WIDTH = 400          # keeps downloads small for consoles and slow links
TIMEOUT = (3.05, 8)        # connect, read seconds
MAX_JSON_BYTES = 256 * 1024


def _get(params, user_agent, session=None):
    s = session or requests
    r = s.get(API, params=dict(params, format="json", formatversion="2"),
              headers={"User-Agent": user_agent}, timeout=TIMEOUT, stream=True)
    r.raise_for_status()
    body = r.raw.read(MAX_JSON_BYTES + 1, decode_content=True)
    if len(body) > MAX_JSON_BYTES:
        raise ValueError("Wikipedia response too large")
    import json
    return json.loads(body)


def _clean(s):
    return unescape(TAG_RE.sub("", s or "")).strip()[:500]


def fetch_cover(page_title, user_agent, session=None):
    """Return dict(found, usable, url, source_url, attribution, license, reason)."""
    data = _get({"action": "query", "prop": "pageimages", "piprop": "thumbnail|name",
                 "pithumbsize": THUMB_WIDTH, "titles": page_title, "redirects": 1}, user_agent, session)
    pages = (data.get("query") or {}).get("pages") or []
    if not pages or pages[0].get("missing"):
        return {"found": False, "usable": False, "reason": "No Wikipedia page with that title."}
    page = pages[0]
    thumb = (page.get("thumbnail") or {}).get("source")
    name = page.get("pageimage")
    if not thumb or not name:
        return {"found": False, "usable": False, "reason": "The page has no lead image."}
    host = re.match(r"^https://([^/]+)/", thumb)
    if not host or host.group(1) not in ALLOWED_IMAGE_HOSTS:
        return {"found": False, "usable": False, "reason": "Unexpected image host."}
    info = _get({"action": "query", "prop": "imageinfo", "titles": "File:" + name, "iiprop": "url|extmetadata",
                 "iiextmetadatafilter": "LicenseShortName|Artist|Credit|UsageTerms|LicenseUrl"},
                user_agent, session)
    ipages = (info.get("query") or {}).get("pages") or []
    ii = ((ipages[0].get("imageinfo") or [{}])[0]) if ipages else {}
    meta = ii.get("extmetadata") or {}
    license_name = _clean((meta.get("LicenseShortName") or {}).get("value"))
    artist = _clean((meta.get("Artist") or {}).get("value")) or _clean((meta.get("Credit") or {}).get("value"))
    free = bool(license_name and FREE_LICENSE_RE.match(license_name))
    return {
        "found": True, "usable": free, "url": thumb,
        "source_url": ii.get("descriptionurl") or ("https://en.wikipedia.org/wiki/File:" + name.replace(" ", "_")),
        "attribution": artist, "license": license_name or "unknown",
        "reason": "" if free else "Image is not under a verifiably free license, so it was not applied.",
    }
