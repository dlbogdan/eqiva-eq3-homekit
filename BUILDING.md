# Building and using eqiva-eq3-homekit

Short ops guide, current as of 2026-12-14 (after the IDF 5.5.6 upgrade and the
removal of the unused nix flake). History and reasoning live in
`docs/eqiva/BUILD_RECORD.md` (the project's memory: every build, flash and
crash); sdkconfig layering in `docs/eqiva/PROFILES.md`; end-user docs in
`docs/content/` (the website source). The README's *Building from Source*
section carries the raw `idf.py` commands; the scripts below are the canonical
path this project actually builds with.

## Prerequisites

- **ESP-IDF >= 5.5.6** — the floor declared in `main/idf_component.yml`; any
  stable release at or above it works. 5.5.5 is excluded: its NimBLE
  event-queue race panics the door board (28 deaths, fixed upstream, shipped
  in 5.5.6 — BUILD_RECORD.md carries the story and the panic-hunt pointers).
- **An IDF checkout with `IDF_PATH` exported** (e.g. `~/esp/esp-idf`).
  `scripts/_eq3_idf.sh` locates cmake/ninja/esptool in the IDF's Python
  environment: it probes `$IDF_PATH/../python_env` (checkout with the venv
  beside it), then `~/.espressif/python_env/idf*_env`, then falls back to
  `export.sh`.
- **Bun on `PATH`** — the `webui` build target runs `bun install && bun run
  build` in `data/`.
- **Submodules** — `git submodule update --init --recursive`. The
  `HomeSpan/upstream` submodule is the private `dlbogdan/HomeSpan` fork, so
  cloning needs GitHub access (README: `gh auth setup-git`).
- The scripts are bash: Linux/macOS. On Windows, use WSL or the raw `idf.py`
  route from the README.

No nix: the flake was removed 2026-12-14 (nothing consumed it and its pins
had gone stale). Scripts + a local IDF checkout are the build path.

## Board profiles

`scripts/_eq3_profiles.sh` is the single source of truth:

| Profile | SoC | Generated config | Layers (load order) |
| --- | --- | --- | --- |
| `pico32` | `esp32` | `sdkconfig.pico32` | `sdkconfig.defaults` → `.esp32` |
| `tinys3` | `esp32s3` | `sdkconfig.tinys3` | `sdkconfig.defaults` → `.esp32s3` → `.tinys3` |
| `pros3` | `esp32s3` | `sdkconfig.pros3` | `sdkconfig.defaults` → `.esp32s3` → `.pros3` |

The `sdkconfig.<profile>` files are generated and git-ignored.
`scripts/check-sdkconfig-layers.sh` compares a build directory's cached layer
set against this table and prints `DRIFT` when they disagree.

## Build and flash over cable

```sh
./scripts/flash-eq3.sh                    # build + cold-verify + flash app & web (default: tinys3)
./scripts/flash-eq3.sh --target pros3     # another bench board
./scripts/flash-eq3.sh --verify           # cold-verify the image, flash nothing
./scripts/flash-eq3.sh --web-only         # write just the littlefs partition
./scripts/flash-eq3.sh --app-only         # write just the app; both still build
./scripts/flash-eq3.sh --port /dev/ttyUSB0 --baud 460800
```

Always a full `idf.py build` (never `app`), so the web UI and the littlefs
image regenerate together with the app; the filesystem image is then checked
cold, from disk, before anything is written. A cable flash pins the boot slot
it just wrote. Build logs land in `/tmp/eqiva/` (`EQ3_LOG_DIR`). It never
touches the lock: no BLE command, no actuation.

## Update over the network (OTA)

```sh
./scripts/ota-eq3.sh                      # build -> verify -> push web+app -> reboot -> confirm
./scripts/ota-eq3.sh --dry                # everything up to the push, nothing sent
./scripts/ota-eq3.sh --no-build           # push what is already built (still verified)
./scripts/ota-eq3.sh --host 10.9.30.x     # name the board instead of finding it
./scripts/ota-eq3.sh --app-only | --web-only | --full-web
```

Web first, then app, both with `skipReboot`, then one reboot; afterwards the
board is asked who it is — firmware version and OTA slot over WebSocket,
served asset names over HTTP. A version that has not moved is refused (use
`--allow-same-version` to override). The version stamp is
`eqiva-eq3-homekit-<sha>[-dirty]`, set by the root `CMakeLists.txt`.
Environment: `EQ3_HOST`, `EQ3_USER`/`EQ3_PASS` (only when board web auth is
on), `EQ3_OTA_TIMEOUT` (seconds to wait for the board back, default 180).

## Tests and the web UI (no board needed)

```sh
cmake -S test/host -B build-host && cmake --build build-host
ctest --test-dir build-host --output-on-failure   # all host suites (protocol + policies)
# Optional ThreadSanitizer run of the concurrency suites (build a second dir or add
# -DEQIVA_HOST_TSAN=ON at configure time):
setarch "$(uname -m)" -R ctest --test-dir build-host -R _tsan_ --output-on-failure
./scripts/check-web-eq3.sh                # front-end flow logic
./scripts/webassets-eq3.sh                # board's web partition vs this build's data/dist
```

The same suites run in CI on every PR and push (`.github/workflows/host-checks.yml`,
called from `pr.yml` and `esp32.yml`): `host-tests` (normal + TSan builds),
`ddk-host-tests`, and `web-checks`. They are required checks alongside the firmware
build matrix and the LittleFS image build.

The web UI alone: `cd data && bun install && bun run build` (`npm run dev` =
vite dev server, `npm run check` = svelte-check).

## Day-to-day board scripts

| Script | What it does |
| --- | --- |
| `status-eq3.sh` | one-glance view: registration, last BLE session, memory left |
| `act-eq3.sh` | ask the worker to do one thing and watch the outcome (`act-eq3.sh s` = status read only, no motion, safe) |
| `pair-eq3.sh` | register an EQIVA Key Card against the lock in front of you |
| `request-eq3.sh` | accepted-request invariants against a live board |
| `mqtt-eq3.sh` | the MQTT path: `watch [seconds]` captures broker traffic; send commands |
| `webassets-eq3.sh` | compare the board's web partition against `data/dist` without pushing |
| `eqiva_console.py` | capture the console of a native-USB ESP32-S3 (ProS3, no UART bridge) |
| `eqiva_wifi.py` | provision a ProS3 over USB via HomeSpan's interactive W command |
| `eqiva_flash.py` | flash a ProS3 over native USB without touching a button |

`act-`, `pair-` and `request-eq3.sh` are live bench tools: they move real
hardware — read each script's header before the first run. The board's own
JSON endpoints (`/eqiva/status`, `/debug/watch` for the panic box) answer
without any of them.

## First boot and everyday use

Details in `docs/content/setup.md` (wiring, presets, recovery); the short
form:

1. Flash a release's `*.firmware.factory.bin` at `0x0` (esptool or the
   browser flasher), or build and flash with the scripts above.
2. On first boot the board raises an access point `HK_{XXXXXX}` (password
   `HomeKey$123$`, changeable). Join it, open the captive portal at
   `http://192.168.4.1`, set Wi-Fi, the HomeKit pairing code (default
   `466-37-726`), the HomeKey pass color, and the hardware tab (NFC reader
   type and pins — or `none` for a lock build without a reader — Ethernet).
3. Save; the board joins Wi-Fi and shows its IP. Pair in the Apple Home app
   with the code. The web UI at the board's IP is the everyday control
   surface; EQIVA Key Card registration and the HomeKey tap path are covered
   by the README's *EQIVA EQ3 firmware* section and the site docs.
4. A sealed enclosure stays reachable: with `apOnWifiLossEnabled` (default
   on), the AP rises again after the uplink has been down continuously for
   `apOnWifiLossGraceSeconds` (default 120).

## Where to look next

- `docs/eqiva/BUILD_RECORD.md` — toolchain table, every recorded build and
  flash, the panic-hunt history
- `docs/eqiva/PROFILES.md` — why the sdkconfig layering works the way it does
- `docs/content/` — user docs: setup, configuration, automations, mqtt,
  updates, troubleshooting, API
- `main/idf_component.yml` + `dependencies.lock` — component pins; builds
  rewrite the lock when the manifest moves (the `manifest_hash` refreshes
  itself on the next build)
