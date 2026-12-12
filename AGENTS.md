# AGENTS.md

## Purpose

Serenity: MeshCore companion firmware for ESP32 boards with a chat page built in (the Farscape web companion). It started as a copy of MeshCore-EastMesh, which is built on upstream MeshCore; everything except the web companion and the MeshCore code it uses has been removed.

- the web companion: `examples/companion_radio/FarscapeWeb.*` and `MyMeshWeb.cpp`, the page in `src/helpers/web/companion/`, and the `FARSCAPE_WEB` hooks in `examples/companion_radio/MyMesh.cpp` and `main.cpp`
- one or more `*_companion_radio_web` builds per ESP32 board in `variants/<board>/platformio.ini`
- MeshCore's core (`src/`), kept close to upstream so fixes can be brought across

## Principles

- Minimal, targeted changes
- Keep MeshCore core code (`src/` outside `src/helpers/web/`) close to upstream; prefer adding over changing it
- Keep companion changes behind `FARSCAPE_WEB` where they touch `examples/companion_radio/`, so the code stays easy to compare with MeshCore's companion
- Avoid unrelated refactors

## Web companion rules

- **Threading:** the web server runs on its own task. Anything touching the mesh, contacts, channels or message history must run on the main loop: go through `FarscapeWeb::submit()` as `/api/farscape` and `/api/command` do.
- **Page source:** edit `src/helpers/web/companion/*.html`, then run `python3 tools/build-companion-panel.py` and commit the regenerated `src/helpers/web/CompanionPanelHtml.h` (the pages gzipped, served with `Content-Encoding: gzip`) with it. Never edit the header by hand.
- **API changes:** keep `tools/companion-panel-mock.py` answering the same as `MyMeshWeb.cpp`.
- **Browser support:** the page supports current browsers and Safari 15 (iOS/iPadOS 15). Don't use features missing there (`<dialog>`, `color-mix()`, `dvh`, `:has()`, `Array.prototype.at`, `structuredClone`), or add a fallback that runs only where the feature is missing. Time double taps yourself rather than trusting `click.detail`.
- **Testing the page:** drive it against the mock in a browser, normally and with touch (`hasTouch`) at phone size, and say what you checked and whether a fallback was needed.
- **Memory:** boards without PSRAM are tight. Allocate large buffers with `heap_caps_malloc` preferring SPIRAM, as `FarscapeWeb` and `WebPanelServer` do, and keep per-request buffers off the httpd stack. The server is plain HTTP on port 80; there is no TLS.
- **Boards:** every board's web builds follow the same recipe (see `docs/local-builds.md`, Adding a board). Changing what the builds need (a flag, a source folder, a library) means changing every `*_companion_radio_web` env.

## Docs (update in the same change when practical)

| Change | File |
| --- | --- |
| Behaviour, page, setup, CLI | `docs/companion-web.md` |
| Building, flashing, history size, adding boards | `docs/local-builds.md` |
| Boards added or removed | `README.md` (Supported boards), `docs/companion-web.md` |
| Page look (worth new screenshots) | `docs/_assets/companion_web_*.png` (see below) |

### Screenshots

README and docs screenshots come from the mock, never from a real device: run `python3 tools/companion-panel-mock.py --quiet --seed 7`, sign in, change the password (so the default-password bar is hidden) and capture at a device scale factor of 2. Keep the existing file names.

## Tooling

- Use `uv` + PlatformIO via `uv run`; don't assume a global `pio`.

### Build Policy

Builds are expensive. Don't build firmware for docs-only changes or page-only changes (HTML/CSS/JS in `src/helpers/web/companion/`): regenerate the header and test against the mock instead. Build when C++ or build configuration changed. After changing shared code, build at least one ESP32-S3 board with PSRAM (`heltec_v4_companion_radio_web`), one without (`Heltec_v3_companion_radio_web`), one classic ESP32 (`Tbeam_SX1262_companion_radio_web`) and one ESP32-C3 (`Xiao_C3_companion_radio_web`).

### Commands

```bash
uv sync
uv run pio run -e <env>
uv run pio run -e heltec_v4_companion_radio_web -t upload --upload-port <port>
uv run pio device monitor --port <port> --baud 115200
uv run pio test -e native
python3 tools/build-companion-panel.py [--check]
python3 tools/companion-panel-mock.py [--port 8080] [--quiet] [--seed N]
uv run --group docs zensical serve
```

List the builds:

```bash
grep -ho '^\[env:[^]]*' variants/*/platformio.ini | cut -c6-
```

## Key Files

- `examples/companion_radio/FarscapeWeb.h`, `FarscapeWeb.cpp`: Wi-Fi (`NetworkService`), the web server (`WebService`), message history, main-loop hand-off, web companion CLI
- `examples/companion_radio/MyMeshWeb.cpp`: `/api/farscape` JSON API
- `examples/companion_radio/MyMeshEink.cpp`, `src/helpers/web/EinkPage.*`: the e-reader page (`/eink`), drawn on the device; `EinkPage` is plain C++ with native tests in `test/test_eink_page`, and the mock has a Python copy to keep in step
- `examples/companion_radio/MyMesh.cpp`, `main.cpp`: `FARSCAPE_WEB` hooks (history, ACKs, CLI, deferred TCP/mDNS start)
- `src/helpers/web/companion/`: page source; `src/helpers/web/CompanionPanelHtml.h` is generated from it
- `src/helpers/web/WebPanelServer.cpp`, `WebService.cpp`: HTTP server, sign-in, firmware upload
- `src/helpers/NetworkService.cpp`: Wi-Fi station, setup network, NTP
- `variants/<board>/platformio.ini`: board settings and `*_companion_radio_web` builds
- `tools/`: page generator and mock device
- `docs/`: docs site (`mkdocs.yml`)

## Releases

There is no release flow. Don't add release tags unless asked.

CI: `.github/workflows/build.yml` runs on pushes to `main`, merged pull requests, `v*` tags and by hand. It checks the page header is up to date, runs the native tests, then builds every `*_companion_radio_web` env (taken from `variants/*/platformio.ini`, so new boards are picked up) and keeps each one's `firmware.bin` and merged image as a run artifact. A tag also publishes them as a GitHub release with `SHA256SUMS`; `tests/test_release_workflow.py` checks the workflow.

## Pulling in Upstream Changes

This repository has no shared git history with MeshCore-EastMesh or MeshCore: it started as a copy of `xJARiD/MeshCore-EastMesh` at `6023dce74f72f309c5828ae3ea0314b21269fcaf`, which tracks MeshCore. When asked to bring in upstream fixes:

- compare upstream from that commit (or the last one brought in) to the commit wanted, and apply the parts that touch code still here, on a branch
- resolve conflicts so the web companion keeps working
- say in the commit message which upstream commit the changes come from

Develop on a branch and merge to `main`; there is no `develop` branch.

## Scope Boundaries

Do NOT (unless asked):

- add non-companion builds (repeaters, room servers, sensors) or non-ESP32 boards back
- add release tags or release workflows
- expand the CLI without updating docs
- introduce new versioning schemes

## Commit Messages

Use concise, conventional prefixes: `feat:`, `fix:`, `docs:`, `chore:`, `refactor:`. Keep messages short and scoped.

## Decision Rule

If a change isn't clearly for the web companion or explicitly requested, don't modify MeshCore core code. When uncertain, prefer no change or ask.
