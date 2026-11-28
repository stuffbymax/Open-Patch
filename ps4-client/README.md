# Open Patch for PS4

The console application. See `../docs/architecture.md` for the design and the list of what is and is not verified on hardware.

## Build the package

You need Linux (or macOS), `clang`/`clang++` 18 or newer, `ld.lld`, and the [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) (tested with v0.5.4, asset `toolchain-llvm-18.tar.gz`).

```
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
make
```

The result is `IV0000-OPAT00001_00-OPENPATCH0000001.pkg`.

If `PkgTool.Core` stops with "No usable version of libssl" or "Cannot get required symbol ERR_put_error", it needs OpenSSL 1.1. Unpack `libssl1.1` into a private folder and run:

```
export CLR_OPENSSL_VERSION_OVERRIDE=1.1
export LD_LIBRARY_PATH=/path/to/libssl1.1/usr/lib/x86_64-linux-gnu
```

Run `make clean` before switching toolchain versions: object files do not track header changes.

## Install

Install the `.pkg` the way you install other homebrew packages on your homebrew-enabled console (USB drive or a package installer). Open Patch needs access to its own folder `/data/open-patch` and read access to `/user/app` for installed-game detection.

## Use

1. Open Patch starts with the default repository preselected. Go to **Repositories** to add your own (`Triangle`) or remove the default one.
2. **Games** shows the merged catalog. **Updates** lists installed games and their status.
3. Choosing a patch shows its source, size, checksum and compatibility before anything is downloaded.
4. Installing is a separate step with its own verification and confirmation.

Controls: D-pad or left stick to move, `L1`/`R1` to change tab, Cross to select, Circle to go back, Square and Triangle for the actions shown at the bottom of each screen, Options for menus.

Files live in `/data/open-patch`:

| Path | Purpose |
|---|---|
| `settings.json` | Settings |
| `repos/` | Repository list, cached repository files, "My links" |
| `state/downloads.json` | Persistent download queue (unfinished items come back paused) |
| `history.json`, `update_state.json` | Install history, skipped and postponed updates |
| `covers/` | Cached artwork |
| `import/repositories.json` | Put a configuration file here and use Import |
| `export/repositories.json` | Where Export writes |
| `downloads/<TITLEID>/` | Downloaded packages |

## Developer mode (no console needed)

Developer mode shows mock installed games from `/data/open-patch/mock_installed.json`, clearly labelled **MOCK DATA**:

```
{"apps": [{"title_id": "CUSA90001", "title": "Neon Harbor", "version": "1.02", "size": 1234567890}]}
```

It is off by default and the production app never invents installed games.

## Tests and preview on a computer

```
make -f Makefile.host test      # unit tests, AddressSanitizer + UBSan
make -f Makefile.host preview   # renders every screen to /tmp/op_shots/*.ppm
python3 tools/ppm2png.py /tmp/op_shots
```

The host builds need `g++`; the preview also needs `libfreetype-dev`.

## Layout

See `../docs/architecture.md`. `src/core`, `src/repositories`, `src/downloads`, `src/metadata`, `src/settings` and `src/ui` are portable. `src/platform/ps4` and `src/main.cpp` are console only. `src/ui/stb_image.h` is public domain. The Scene2D video helper in `src/platform/ps4` is adapted from the OpenOrbis samples (GPL-3.0, see the toolchain's LICENSE).

## Troubleshooting: crash error CE-34878-0

That code means the application crashed. Open Patch writes progress markers to `/data/open-patch/log.txt` (for example "video ok", "network ok", "frame 1 presented"). After a crash, the **last line** says how far it got. Please report that line plus your firmware and jailbreak. Fixes made so far: no thread-local storage (also disabled in stb_image), explicit 1 MB thread stacks, and heap buffers instead of large stack or TLS buffers.
