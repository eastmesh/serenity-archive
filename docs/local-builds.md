# Build and Flash

Every pull request merged into `main` is built by GitHub Actions: open the latest **Build firmware** run on the repository's Actions tab and download your board's artifact (signed in to GitHub). Version tags such as `v0.5.0` also build every target and publish a GitHub release with individual OTA `.bin` files, merged full-flash `.bin` files, and `SHA256SUMS`. The artifacts and release files are named after the build: `serenity-<build>.bin` is the image for updating from the page, and `serenity-<build>-merged.bin` is the full-flash image to write at `0x0`. Or build the firmware from source as below. The repository uses [uv](https://docs.astral.sh/uv/getting-started/installation/) for Python tooling and runs PlatformIO through `uv run`.

## Setup

From the repository folder:

```bash
uv sync
```

## Build and flash

Every build is named `<board>_companion_radio_web`. List them:

```bash
grep -ho '^\[env:[^]]*' variants/*/platformio.ini | cut -c6-
```

Build and flash one over USB:

```bash
uv run pio run -e heltec_v4_companion_radio_web -t upload
```

Add `--upload-port <port>` when more than one serial device is connected. The first build downloads the ESP32 toolchain, which takes a few minutes.

Build without flashing; the firmware for updating from the page is then `.pio/build/<build>/firmware.bin`:

```bash
uv run pio run -e heltec_v4_companion_radio_web
```

After a full flash erase, flash the merged image at `0x0` instead (use your board's chip: `esp32`, `esp32s3`, `esp32c3` or `esp32c6`):

```bash
uv run pio run -e heltec_v4_companion_radio_web -t mergebin
uv run pio pkg exec -p tool-esptoolpy -- esptool.py --chip esp32s3 --port <port> write_flash 0x0 .pio/build/heltec_v4_companion_radio_web/firmware-merged.bin
```

Watch the serial log:

```bash
uv run pio device monitor --port <port> --baud 115200
```

## Message history size

The device keeps 2,000 messages on boards with PSRAM and 160 on boards without, and saves them in flash (`/farscape_history` in SPIFFS) so they survive a restart, with which messages have been read in `/farscape_read`. The file is made at first start as large as the history, or smaller when the flash is short of room (it keeps a quarter of the file system free for contacts and channels); with less room than 32 messages the history isn't saved and starts again at each restart. Set `-D FARSCAPE_HISTORY_SIZE=<n>` in a build's `build_flags` to change it. Without PSRAM, the history comes from the same internal RAM Wi-Fi and the web server need, so raise it with care.

## Working on the page

The page's source is in `src/helpers/web/companion/`. After changing it, regenerate the header the firmware embeds, and commit both:

```bash
python3 tools/build-companion-panel.py
python3 tools/build-companion-panel.py --check   # fails if the header is out of date
```

The header holds the pages gzipped (about a quarter of their size), and the device sends them as they are with `Content-Encoding: gzip`.

Try the page without a device, with made-up contacts and traffic, at `http://127.0.0.1:8080/` (password `password`):

```bash
python3 tools/companion-panel-mock.py
```

## Adding a board

Each board's `variants/<board>/platformio.ini` has its shared settings and one or more `*_companion_radio_web` builds. To add an ESP32 board, start from the build of a similar board (same chip, and PSRAM or not) and change `extends` and the board-specific flags. A board needs Wi-Fi, so ESP32, ESP32-S3, ESP32-C3 and ESP32-C6 boards can be added; nRF52 and RP2040 boards can't.

## Docs

The docs site is built from `docs/` with [Zensical](https://zensical.org/):

```bash
uv run --group docs zensical serve
```
