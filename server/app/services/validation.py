"""Input validation shared by the API, the admin UI and repository import.

Everything here treats its input as untrusted.
"""
import ipaddress
import re
import socket
from urllib.parse import urlsplit

TITLE_ID_RE = re.compile(r"^[A-Z]{4}\d{5}$")
VERSION_RE = re.compile(r"^\d{1,4}(\.\d{1,4}){1,3}$")
SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")
# Letters, digits and a few safe punctuation characters; must end in .pkg; no separators.
FILENAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._()\[\] \-]{0,200}\.pkg$")
DATE_RE = re.compile(r"^\d{4}-\d{2}-\d{2}$")
MAX_URL_LEN = 2048


class ValidationError(ValueError):
    def __init__(self, message, field=None):
        super().__init__(message)
        self.message = message
        self.field = field


def title_id(value):
    value = (value or "").strip().upper()
    if not TITLE_ID_RE.match(value):
        raise ValidationError("Title ID must be four letters followed by five digits, e.g. CUSA00000.", "title_id")
    return value


def version(value, field="version"):
    value = (value or "").strip()
    if not VERSION_RE.match(value):
        raise ValidationError("Version must look like 1.05 or 1.2.3.", field)
    return value


def filename(value):
    value = (value or "").strip()
    if ".." in value or "/" in value or "\\" in value or not FILENAME_RE.match(value):
        raise ValidationError("Filename must be a plain .pkg name without path separators.", "filename")
    return value


def sha256(value):
    value = (value or "").strip()
    if not value:
        return None
    if not SHA256_RE.match(value):
        raise ValidationError("SHA-256 must be 64 hexadecimal characters.", "sha256")
    return value.lower()


def text(value, field, max_len, required=False):
    value = (value or "").strip()
    if required and not value:
        raise ValidationError("%s is required." % field.replace("_", " ").capitalize(), field)
    if len(value) > max_len:
        raise ValidationError("%s is too long (max %d)." % (field.replace("_", " ").capitalize(), max_len), field)
    if any(ord(c) < 32 and c not in "\n\r\t" for c in value):
        raise ValidationError("%s contains control characters." % field.replace("_", " ").capitalize(), field)
    return value


def size(value, max_size):
    if value in (None, ""):
        return None
    try:
        n = int(value)
    except (TypeError, ValueError):
        raise ValidationError("Size must be a whole number of bytes.", "size")
    if n < 0 or n > max_size:
        raise ValidationError("Size is out of range.", "size")
    return n


def release_date(value):
    value = (value or "").strip()
    if not value:
        return None
    if not DATE_RE.match(value):
        raise ValidationError("Release date must be YYYY-MM-DD.", "release_date")
    return value


def _is_public_ip(ip):
    return ip.is_global and not ip.is_multicast


def url(value, field="url", allow_private=False, resolve=False):
    """Validate an http(s) URL.

    Blocks: other schemes, embedded credentials, control characters, and (unless
    allow_private) hosts that are or resolve to private, loopback, link-local or
    otherwise non-global addresses. This is SSRF hardening: the server never fetches
    catalog URLs itself, but clients and future features might.
    """
    value = (value or "").strip()
    if not value or len(value) > MAX_URL_LEN:
        raise ValidationError("URL is empty or too long.", field)
    if any(ord(c) <= 32 or ord(c) == 127 for c in value):
        raise ValidationError("URL contains spaces or control characters.", field)
    try:
        parts = urlsplit(value)
        port = parts.port
    except ValueError:
        raise ValidationError("URL is malformed.", field)
    if parts.scheme not in ("http", "https"):
        raise ValidationError("Only http:// and https:// URLs are allowed.", field)
    if not parts.hostname:
        raise ValidationError("URL has no host.", field)
    if parts.username or parts.password:
        raise ValidationError("URLs with embedded credentials are not allowed.", field)
    if port is not None and not (0 < port < 65536):
        raise ValidationError("URL port is invalid.", field)
    if allow_private:
        return value
    host = parts.hostname
    try:
        ip = ipaddress.ip_address(host)
    except ValueError:
        ip = None          # a DNS name, handled below
    if ip is not None:
        if not _is_public_ip(ip):
            raise ValidationError("URL points to a private or reserved address.", field)
        return value
    if host.lower() in ("localhost",) or host.lower().endswith((".local", ".internal", ".localhost")):
        raise ValidationError("URL points to a local host name.", field)
    if resolve:
        try:
            infos = socket.getaddrinfo(host, port or (443 if parts.scheme == "https" else 80),
                                       proto=socket.IPPROTO_TCP)
        except socket.gaierror:
            raise ValidationError("URL host does not resolve.", field)
        for info in infos:
            if not _is_public_ip(ipaddress.ip_address(info[4][0])):
                raise ValidationError("URL host resolves to a private or reserved address.", field)
    return value


def patch_fields(data, cfg):
    """Validate a patch dict (API/import shape). Returns normalised dict with mirrors list."""
    allow_private = cfg["ALLOW_PRIVATE_URLS"]
    resolve = cfg["URL_RESOLVE_CHECK"]
    mirrors_in = data.get("mirrors") or []
    if isinstance(mirrors_in, str):
        mirrors_in = [m for m in mirrors_in.splitlines() if m.strip()]
    if not isinstance(mirrors_in, list) or len(mirrors_in) > 10:
        raise ValidationError("Mirrors must be a list of at most 10 URLs.", "mirrors")
    out = {
        "version": version(data.get("version")),
        "filename": filename(data.get("filename")),
        "size": size(data.get("size"), cfg["MAX_PATCH_SIZE"]),
        "url": url(data.get("url"), "url", allow_private, resolve),
        "sha256": sha256(data.get("sha256")),
        "notes": text(data.get("notes"), "notes", 2000),
        "release_date": release_date(data.get("release_date")),
        "mirrors": [url(m, "mirrors", allow_private, resolve) for m in mirrors_in],
    }
    rbv = (data.get("required_base_version") or "").strip()
    out["required_base_version"] = version(rbv, "required_base_version") if rbv else None
    return out


def game_fields(data, cfg):
    out = {
        "title_id": title_id(data.get("title_id")),
        "title": text(data.get("title"), "title", 200, required=True),
        "description": text(data.get("description"), "description", 4000),
        "cover_url": None,
    }
    cover = (data.get("cover") or data.get("cover_url") or "").strip()
    if cover:
        out["cover_url"] = url(cover, "cover", cfg["ALLOW_PRIVATE_URLS"], cfg["URL_RESOLVE_CHECK"])
    out["wikipedia_title"] = text(data.get("wikipedia_title"), "wikipedia_title", 200) or None
    return out
