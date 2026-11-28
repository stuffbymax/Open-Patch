# Architecture

Open Patch has three independent parts. Any of them can be replaced.

```
 repository.json  <---- any web server, GitHub Pages, or the Open Patch server
        ^
        | HTTP(S), JSON, untrusted
        |
 PS4 app (ps4-client) ---- direct HTTP(S) ----> package hosts (yours, a CDN, mirrors)
        |
        +-- reads installed games from the console, installs only after you confirm
```

The Open Patch website is **one repository among many**. The app ships with its address preselected, and you can remove it.

## Server (`server/`)

Flask, Flask-Cors, Flask-Limiter and SQLite. Server-rendered templates, about 150 lines of CSS and 10 lines of JavaScript.

| Module | Responsibility |
|---|---|
| `app/routes/api.py` | Public read-only REST API under `/api/v1` |
| `app/routes/web.py` | Home, catalog, game pages, repository browser, docs, fallback cover images, optional local file host |
| `app/routes/admin.py` | Maintainer UI: session login, CSRF, rate limiting, CRUD, import, artwork lookup |
| `app/services/validation.py` | All input validation: title IDs, versions, file names, checksums and URLs with SSRF checks |
| `app/services/repository.py` | Builds and validates repository documents, import and upsert |
| `app/services/wikipedia.py` | Cover lookup through the MediaWiki Action API with license checks |
| `app/services/security.py` | Password verification, CSRF tokens, `admin_required` |

Security decisions:

- **No file proxying.** The server only stores and serves links, so it cannot become a bandwidth bottleneck.
- **SSRF.** Stored URLs must be http or https, carry no credentials, and must not be (or resolve to) private, loopback, link-local or otherwise non-global addresses. The server itself only fetches fixed Wikipedia hosts.
- **Path traversal.** File names are validated against a strict pattern, and the optional file host uses `send_from_directory`.
- **Admin.** Disabled unless `ADMIN_PASSWORD_HASH` is set. Passwords are verified with scrypt, comparisons are constant time, logins are rate limited, forms carry CSRF tokens, cookies are HttpOnly and SameSite.
- **Headers and errors.** CSP, `X-Frame-Options`, `nosniff`. API errors are JSON, unexpected exceptions are logged server-side only.
- **CORS.** `/api/*` only, GET and HEAD only, origins from `CORS_ORIGINS`.

## Console app (`ps4-client/`)

C++17 for the OpenOrbis PS4 toolchain. The code is split so that everything except the thin `platform/ps4` layer builds and is tested on a normal computer.

| Folder | Contents | Host-tested |
|---|---|---|
| `src/core` | JSON parser, SHA-256, validation, URL parsing, file helpers | yes |
| `src/repositories` | Repository model and parser, catalog merging, repository manager (add, remove, reorder, enable, import/export, cache, "My links") | yes |
| `src/downloads` | `IHttpClient`, download manager (queue, concurrency, resume, retry, mirrors, checksum, package check), package inspector | yes |
| `src/metadata` | PARAM.SFO reader, installed-app interface, update checker, install verification, history, installer interface | yes |
| `src/settings` | Settings | yes |
| `src/ui` | Software renderer and the whole UI (`App`) | yes (screenshot tool) |
| `src/platform/ps4` | libSceHttp transport, installed-game scan, BGFT installer, video output | no, console only |

### Update logic

`CheckUpdates` is a pure function from installed apps, catalog and user decisions to a status per app. It never touches the network.

1. Match by title ID.
2. A patch is a candidate only if its version is newer than the installed one.
3. Compatibility comes from `required_base_version`: installed at or above it is *compatible*, below it is *incompatible*, missing is *unknown*.
4. The recommended update is the highest version whose compatibility is **established**. A higher number alone is never enough.
5. Skipped and snoozed versions are hidden from the status but listed, and can be restored.

If the title is in no repository the status is "Not in any repository", and if the console did not report a version it is "Installed version unavailable". The app does not claim "up to date" in either case.

### Download safety

Repository data is untrusted. Parsing skips invalid entries and counts them. Before a file is accepted the engine checks the declared size, the SHA-256 if one is listed, and the package header (magic number and the title ID inside the content ID). A file that fails is deleted and the next mirror is tried. Nothing is installed automatically: the install step re-verifies the file, shows warnings, and needs a confirmation. History records "Submitted" until the console confirms completion and a rescan shows the new version.

## What could and could not be verified

This project was built and tested in a Linux sandbox without a PlayStation 4. Be precise about what that means.

| Area | Status |
|---|---|
| Flask server, API, admin, validation | Built and covered by 60 automated tests. Run live and checked with curl. |
| Console app logic (parsing, updates, downloads, history, settings) | Built and covered by about 150 automated checks under AddressSanitizer and UBSan, including resume, retries, mirrors, corrupt and malicious input. |
| UI layout | Rendered through the real UI code to screenshots on the host. |
| Console build | Compiles and links with the OpenOrbis toolchain v0.5.4 (LLVM 18) and packages into a `.pkg`. |
| **Everything that touches the console** | **Not run on hardware.** Video output, controller, libSceHttp/TLS, the installed-game scan paths, the BGFT installer and file permissions follow the OpenOrbis samples and headers but are unverified. |

### Console limitations and open questions

| Topic | Detail |
|---|---|
| Environment | Needs a console that runs unsigned homebrew and grants file access. The package is fake-signed in the OpenOrbis way. Which firmware versions work depends on the jailbreak you use, not on Open Patch. |
| Installed-game detection | Reads `/user/app` and each game's PARAM.SFO from `/system_data/priv/appmeta/<id>/` or `/user/appmeta/<id>/`. If the folders are not readable it says so and shows "unavailable" instead of inventing data. Whether the version field reflects installed patches on every firmware is **unverified**. |
| Version and size | Version is `APP_VER` (falling back to `VERSION`). Size is the sum of `app.pkg` and `patch.pkg` when they can be read, otherwise unavailable. |
| Installing | Uses `sceBgftServiceIntDebugDownloadRegisterPkg` and the BGFT progress call. It is **experimental**. If the service cannot start, the app shows where the verified file is and says to install it with another compatible method. |
| HTTPS | Uses the console's certificate store. If certificates cannot be verified the setting "Verify HTTPS certificates" can be turned off (a warning is shown), but prefer HTTP hosts with checksums or a trusted certificate. |
| Free space | The SDK headers do not expose a free-space call, so there is no pre-check. A full disk is reported when a write fails. |
| Text input | A built-in on-screen keyboard is used. System IME dialogs are not used. |
| Buttons | Cross accepts and Circle goes back. Regional button swapping is not handled. |
| Artwork | PNG and JPEG covers up to 1 MB are decoded in memory (stb_image) and cached on disk. Cover URLs are hotlinked from whichever repository supplies them. |
| Font | IBM Plex Sans (SIL Open Font License) loaded through the console's FreeType module. If the font fails to load the app shows a red screen instead of text. |

### Firmware support matrix

| Feature | Status |
|---|---|
| Installed application detection | Unverified. Depends on the jailbreak granting read access to the folders above. |
| Version retrieval | Unverified (see above). |
| Package installation via BGFT | Unverified and experimental. |
| Downloading, verification, repositories, updates logic | Do not depend on the firmware; they only need network and write access to `/data/open-patch`. |

### Please report results

A community test matrix is the only way to fill in the firmware table. In the app, Settings, About and capabilities shows what the console reported. Useful reports say: firmware, jailbreak, whether the installed list appeared, whether versions were right, and whether installing worked.
