# Build record

Dated build and bring-up notes. For current work and acceptance criteria see [PLAN.md](PLAN.md).

## Project origin and initial build

| Item | Value |
| --- | --- |
| Upstream | `https://github.com/rednblkx/HomeKey-ESP32` |
| Base tag | `v0.9` |
| Base commit | `1bc425ff69b6627f5669b2a0a2d7fdeafe7454fc` (2026-09-22) |
| Original local branch | `eqiva` |
| Current checkout | `main` on [`dlbogdan/eqiva-eq3-homekit`](https://github.com/dlbogdan/eqiva-eq3-homekit) |

The archived `dlbogdan/HomeKey-ESP32` (`main` at `0f766e2`) was reviewed but
was not used as the base. Its Gate Control commits are unrelated to the EQ3
firmware. EQ3 has its own NFC **None** support. The separate
[`dlbogdan/HomeKey-ESP`](https://github.com/dlbogdan/HomeKey-ESP) supplied the
Wi-Fi recovery guide and is not required to build EQ3.

Submodule pins at upstream `v0.9`, for reading the initial build records below.
Current pins are in the [README](../../README.md#git-submodule-pins); in
particular, EQ3 now uses `dlbogdan/HomeSpan` at `684adc5` instead of upstream
`0a82a568`.

```
28e5a13d  components/DigitalDoorKey
0a82a568  components/HomeSpan/upstream      (2.1.6)
6a7c80d9  components/loggable
49516baf  components/loggable_espidf
306d59d5  components/msgpack-c/upstream
e1105d79  components/pn532_cxx
aeaacb67  components/pn532_hal
db5cb56b  components/pn7160
```

## Toolchain

| Tool | Version | Path |
| --- | --- | --- |
| ESP-IDF | v5.5.6 | `/home/dlbogdan/esp/esp-idf` (git checkout; upgraded from v5.5.5 on 2026-12-14, see below) |
| Activation | no eim activate script on this machine; builds resolve `IDF_PATH` + the IDF's `export.sh` and the python env beside the checkout (`scripts/_eq3_idf.sh`) | |
| C compiler (esp32/s3 Xtensa) | `xtensa-esp-elf-gcc` crosstool-NG esp-14.2.0_20260121, GCC 14.2.0 | |
| CMake | 3.30.2 | `~/.espressif/tools/cmake/3.30.2` |
| Ninja | 1.12.1 | `~/.espressif/tools/ninja/1.12.1` |
| Python | 3.14.0 (IDF venv) | |

`main/idf_component.yml` declares `idf: >=5.5.6` — raised from the `v0.9`
base's `>=5.5.5` on 2026-12-14, because 5.5.5 is the version the panic hunt
(below; evidence banked in `~/eq3-watch/panic-hunt.md`) showed panicking the
door board — and CI builds with `v5.5.6`. The locally pre-existing ESP-IDF
v5.5.4 fails dependency solving for this base, so v5.5.5 was installed with
`eim` rather than relaxing the version constraint.

## Commands

```sh
source ~/.espressif/tools/activate_idf_v5.5.6.sh
idf.py set-target esp32s3
idf.py build

# Protocol layer, no hardware needed
cmake -S test/host -B build-host && cmake --build build-host
./build-host/eqiva_host_tests

# Front-end flow logic, no hardware and no browser needed
./scripts/check-web-eq3.sh
```

## Results

| Date | What | Result |
| --- | --- | --- |
| 2026-12-01 | `v0.9` unmodified, target `esp32s3`, IDF v5.5.4 | Fails: managed dependency solve rejects `idf >=5.5.5` |
| 2026-12-01 | `v0.9` unmodified, target `esp32s3`, IDF v5.5.5 | Builds |
| 2026-12-01 | `eqiva` protocol component, host vectors from the keyble reference | 177 checks, 0 failures |
| 2026-12-01 | `eqiva` + `eqiva_ble` + controller/store/HTTP, target `esp32s3` | Builds: app `0x1d9a90` (1,940,112 B) in a 4 MB partition, 54% free |
| 2026-12-01 | same, target `esp32` with upstream `with_ota.csv` | App `0x1dee50` (1,961,552 B), 4,528 B free |
| 2026-12-01 | current EQIVA app including BLE memory reservation and Wi-Fi diagnostics, `esp32` | App build passed; `0x1df7c0` of `0x1e0000` bytes, 2,112 B free. Not hardware-tested. |
| 2026-12-01 | first flash, ProS3, `CONFIG_SPIRAM_MODE_OCT=y` | Boot aborts at PSRAM init: `octal_psram: PSRAM chip is not connected, or wrong PSRAM line mode` then `cpu_start: Failed to init external RAM!`, in a reboot loop. The ProS3's 8 MB PSRAM is quad, so the image was rebuilt with `CONFIG_SPIRAM_MODE_QUAD=y` |
| 2026-12-03 | Wi-Fi onboarding page logic, `test/web/handoff_flow_test.mjs` | 38 checks, 0 failures; fails when the continue link moves back to `/` and when `?continue=1` stops starting the hand-over |
| 2026-12-05 | host suites re-run from a clean build directory | `test/host`: 246 checks, 0 failures. `scripts/check-web-eq3.sh`: 72 checks, 0 failures (38 hand-off + 34 poll-interval). Neither is run by any workflow |
| 2026-12-05 | fresh `esp32s3` app build of the current tree (IDF v5.5.5, `sdkconfig.defaults` plus the `sdkconfig.defaults.esp32s3` layer named on the command line — correction 2026-12-10: IDF does **not** auto-include a per-target layer, `tools/cmake/project.cmake` adds `sdkconfig.defaults` alone, so this row's wording hid the fact that the layer set was whatever that hand-run passed; `with_ota_16mb.csv`) | Builds: app `0x1e3740` (1,980,224 B), 2,214,080 B free in a 4 MB slot (53 %) |
| 2026-12-05 | fresh `esp32` app build (`sdkconfig.defaults` + `sdkconfig.defaults.esp32`, `with_ota.csv`) | Does not fit: 2,003,904 B against a 1,966,080 B slot, 37,824 B over (`overflow 0x93c0`). |
| 2026-12-05 | `build-tinys3` app rebuilt after the documentation pass (the only source changes were three comment lines) | Builds: app 1,980,896 B in a 3,145,728 B slot (37 % free), unchanged from 2026-12-04 |
| 2026-12-05 | web packaging | Production gzip assets total 164,838 B. Packing the workflows' 131,072 B LittleFS image fails with `LFS_ERR_NOSPC` before the firmware matrix. TinyS3's 1,835,008 B image is padded; the OTA size guard detects an oversized artifact, not remaining filesystem space. |
| 2026-12-06 | RAM change set, `build-ram-tinys3` (`sdkconfig.defaults` + `.tinys3`, IDF v5.5.5) | Builds: app `0x1e5eb0` (2,001,072 B) in a 3,145,728 B slot, 1,155,920 B free (37 %). Static D/IRAM **173,659 → 144,787 B** (`esp_idf_size`: 42.4 % of the D/IRAM segment, was 50.8 %) |
| 2026-12-06 | same, `esp32s3` through the ProS3/CI layer (`sdkconfig.defaults.esp32s3`, `with_ota_16mb.csv`), now with `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y` | Builds: app `0x1e9460` (2,000,480 B) in a 4 MB slot, 52 % free. `espcoredump` is an in-tree IDF v5.5 component, not a managed component, so the lockfile does not change |
| 2026-12-06 | `with_ota_8mb.csv` rebalanced: `spiffs` 0x1C0000 → 0xE0000, `coredump` 0x40000 added. Resolved by the build: `nvs 0x9000/64K, otadata 0x19000/8K, app0 0x20000/3M, app1 0x320000/3M, spiffs 0x620000/896K, coredump 0x700000/256K` | Full build resolves; `spiffs.bin` **1,835,008 → 917,504 B** for a 165,901 B bundle, so the web push moves 50 % fewer bytes. Table ends at 0x740000, 835,584 B inside 8 MB. `spiffs` keeps its old 0x620000 offset, so only its length moved. `with_ota_16mb.csv` gains the same 0x40000 coredump partition |
| 2026-12-06 | `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y`, two ways | A generated `sdkconfig.<name>` keeps its old decisions, so the first build with the line added still had `ENABLE_TO_NONE=y` - the defaults layers are read only when that file is created. With the panic handler in IRAM (`ESP_PANIC_HANDLER_IRAM=y`, set in `sdkconfig.defaults`) the feature costs 17,052 B of D/IRAM (144,787 → 161,839): `components/espcoredump/linker.lf` puts every `core_dump_*` object in IRAM and drags `esp_flash_api`/`esp_flash_spi_init` with it. With `CONFIG_ESP_PANIC_HANDLER_IRAM=n` in `sdkconfig.defaults.tinys3`: D/IRAM **143,591 B**, 1,196 B better than not enabling coredump, for 19,544 B more flash; app `0x1e9c10` (2,005,008 B) in the 3 MB slot, 36 % free |
| 2026-12-06 | classic `esp32` target, with and without this branch's config block (`with_ota.csv`, slot 0x1E0000 = 1,966,080 B) | Does not fit either way: 2,007,488 B with HEAD's config layers, 2,009,696 B with this branch's (`overflow 0xaa60` = 43,616 B over). It was already over before this change (2026-12-05 row above). A 4 MB board cannot hold two ~2 MB app slots, an NVS, and a filesystem for a 166 KB web bundle: the esp32 target needs either a smaller image (the measured flash items in BENCH "Memory") or a different layout |
 | 2026-12-06 | ProS3 on the bench: `build-pros3` + `sdkconfig.pros3` (`sdkconfig.defaults` + `.esp32s3`), full chip erase then `write_flash @flash_args` | Board identified before writing: ESP32-S3, MAC `60:55:f9:f5:56:a8`, 16 MB Winbond W25Q128 (`ef`/`4018`), flash type quad, native `0x303A:0x1001` USB-Serial/JTAG. Erase 40.9 s; then `bootloader` 18,384 B `@0x0`, table 3,072 B `@0x8000`, otadata 8,192 B `@0x19000`, app 2,006,016 B `@0x20000`, `spiffs.bin` 1,048,576 B `@0x820000`, every write hash-verified. `CONFIG_EQIVA_WIFI_TX_POWER_15_DBM=y` is now in the ProS3 layer too and the board applies it (`Wi-Fi transmit power limit applied: 60 quarter-dBm`). Consequence, intended: NVS went with the erase, so pairing, lock registration and the `Skynet-Machines` credentials are gone; the board came back as setup AP `HK_F9F556AA` at 192.168.4.1 and stays unprovisioned until someone enters them |
 | 2026-12-06 | `scripts/flash-eq3.sh --target pros3` on a board whose bootloader and partition table predate this branch | The script writes only `HomeKey-ESP32.bin` + `spiffs.bin`, so the first flash of this branch left a 32 KB-data-cache bootloader and a table with no `coredump` under a 16 KB-cache app. The app still booted and served (transcript `/tmp/eqiva/pros3_boot_mismatch.log`), so the mismatch is silent, not loud. An app-only flash is not a valid way to test this branch: `esp_core_dump_flash: Found partition 'coredump' @ 920000 262144 bytes` appears only once the table is actually written. Recorded so nobody reads an app-push result as a config result |
 | 2026-12-06 | `CONFIG_ESP32S3_DATA_CACHE_16KB=y` re-examined against the board | The `+16,384 B of internal heap` claim written earlier the same day was wrong and is withdrawn. The `0x3c000000` region `components/heap/port/esp32s3/memory_layout.c` adds under that option never appears in `heap_init` on this board, at either cache size, and the main heap region grew by exactly the D/IRAM reduction (220 KiB → 249 KiB, i.e. 30,024 B against 30,068 B predicted) with nothing on top of it. Probe build `build-c32-pros3` (layer `/tmp/c32.defaults` puts the cache back to 32 KB, same source) is the same-source A/B the comparison was missing |

| 2026-12-06 | HomeSpan `HapOut`: `std::ostream` base removed (its `operator<<` shadowed by decimal formatting), then the `std::streambuf` base removed too, with `TLV8::osprint` templated | `esp_idf_size` on identical trees: esp32 app `.bin` **2,014,112 → 1,853,936 B (−160,176)**, static DRAM 66,328 → 61,736 B; esp32s3 `.bin` **2,006,048 → 1,845,024 B (−161,024)**, static D/IRAM 143,543 → 138,943 B. It is one reference that costs that: the streambuf vtable names `std::locale`, and `libstdc++`'s locale objects carry money/collate/messages/codecvt/num_get/timepunct (31,456 B of money facets alone). Steps, because the intermediate one looked like the whole thing: shadowing `operator<<` while keeping the base = **+112 B**; removing `ostream` only = **−4,480 B**; removing `streambuf` = the rest. The earlier "90,094 B" figure for this item is withdrawn. Equivalence of the encrypted byte stream is checked by `test/host/src/hapbuf_equiv.cpp` (73 chunks identical across the 1023/1024 boundary, 15 integer formats identical) |
| 2026-12-06 | `with_ota_4mb.csv` (nvs 0x10000, otadata 0x2000, app0/app1 0x1D0000, spiffs 0x40000) selected by `sdkconfig.defaults.esp32` | `with_ota.csv`'s 0x20000 littlefs cannot pack the 165,901 B bundle: `LittleFSError -28: LFS_ERR_NOSPC` at `littlefs_spiffs_bin`, so the classic target could not build an image set at all. New table packs `spiffs.bin` 262,144 B and gives a 1,900,544 B slot the cut image (1,853,936 B) fits with 46,608 B to spare. Not OTA-compatible with `with_ota.csv` |
| 2026-12-06 | exception/unwinding tables, `-fno-unwind-tables -fno-asynchronous-unwind-tables` | Dead end, reverted. The map's `.xt.prop` 147,816 B + `.xt.lit` 2,968 B are **not allocated**: `readelf -S` shows no flags, address 0, file offset 0x23e5673, past the end of a 2,014,112 B `.bin`. Flags confirmed applied to 1,684 compile commands via `idf_build_set_property`; image unchanged. Via `CMAKE_C_FLAGS` they were ignored and cost +4,416 B |
| 2026-12-06 | `CONFIG_LOG_DEFAULT_LEVEL_WARN=y` + `LOG_MAXIMUM_LEVEL_INFO=y` probe | +16 B. `CONFIG_LOG_MAXIMUM_EQUALS_DEFAULT=y` at INFO already compiles every debug/verbose call site out, so the 183,114 B string pool is live text (log lines, format strings, the setup portal), not debug residue |
| 2026-12-06 | `CONFIG_ETH_USE_SPI_ETHERNET=n`, and the same with only DM9051/W5500/KSZ8851SNL off | Neither compiles. Arduino's `Ethernet` library needs `spi_host_device_t` from that config, and our own `main/include/eth_structs.hpp` names `ETH_PHY_W5500` in its board presets. The Ethernet block (47,733 B) stays as it is; nothing measured |
| 2026-12-06 | classic ESP32 bench board: `ESP32-PICO-D4`, MAC `30:83:98:c6:18:64`, 4 MB `c8/4016`, `/dev/cu.wchusbserial20320`; `build-pico32` + `sdkconfig.pico32`, chip erase then `write_flash @flash_args` | Erase 3.6 s; `bootloader` 22,720 B `@0x1000`, table 3,072 B `@0x8000`, otadata 8,192 B `@0x19000`, app 1,853,904 B `@0x20000`, `spiffs.bin` 262,144 B `@0x3c0000`, all hash-verified. The board on the previous layout (an Arduino/IDF v4.4-beta1 demo, app 0x140000) was read out in full first and is archived at `/tmp/eqiva/pico32_demo_full.bin` |
| 2026-12-06 | that board's captive-portal run, end to end | Portal worked to the hand-off: DNS answered, `/hotspot-detect.html` 302'd, credentials saved, `connected with Skynet-Machines`, station 10.9.30.90, `POST /setup/finish` accepted — then `Could not schedule the setup access point teardown` and the AP stayed up. That line is `xTaskCreate("ap_off", 8192)` failing to get contiguous internal RAM; a later `POST /setup/finish` succeeded and printed `task ap_off ends with 5196 B of its stack unused` (2,996 B used), so the stack is now 6,144 B and the failure logs `internal heap … free, largest block …`. Heap with the AP up: 23,540 B at web-server start, `internalFree` 55,888 B, largest block 26,624 B; after the AP is gone: 39,064 B and 59,888 B / 31,744 B |

## ProS3 bring-up — 2026-12-01

- **Bluetooth panic:** Arduino startup released BLE controller memory before the
  IDF NimBLE client used it. Including `esp32-hal-alloc-ble-mem.h` in
  `main/main.cpp` preserved it. With the original startup order and PSRAM off,
  the EQIVA worker reached “No lock registered” at 6.6 s. Pairing, Wi-Fi
  association and lock actions remain unverified; the absent PN532 still retries.
- **Isolation:** Disabling PSRAM or moving config loading did not fix the panic.
  Stock IDF v5.5.5 returned `ESP_OK` from `nimble_port_init()` on this ECO1 board.
- **USB recovery:** On the direct Mac connection (`/dev/cu.usbmodem2101`),
  `--before no_reset` flashed from the ROM loader. When an RTS reset returned
  to `waiting for download`, `--after watchdog_reset` booted the app.
- **Build stall:** The app binary was complete while Ninja waited on `vite build`.
  `idf.py app` bypassed the web UI build for the firmware-only test.
- **Setup AP, and why it looked broken:** I had gated `homeSpan.enableAutoStartAP()`
  on the serial console being idle at boot, so the captive portal simply never
  started (`WIFI CREDENTIALS DATA NOT FOUND.  YOU MAY CONFIGURE BY TYPING 'W'`).
  It is unconditional again, as upstream has it. Every "the access point is
  invisible" observation before that fix is void, including the standalone IDF
  `softAP` example test.
- **Mac Wi-Fi scanning is not a usable instrument here:** CoreWLAN scan counts
  varied 3, 5, 13, 14, 20 across runs, and macOS 26 has no `airport -s`. Use a
  phone to confirm an SSID.
- **SSID naming:** the setup SSID is built from the **Bluetooth** MAC, not the
  Wi-Fi base MAC: the classic board advertised `HK_A3D1C306` while its Wi-Fi MAC
  is `c8:c9:a3:d1:c3:04`.
- **Station join:** After USB provisioning, the ProS3 repeatedly reported
  `2 (AUTH_EXPIRE)` at RSSI -76 and never got a lease. Still unexplained; the
  classic ESP32 in the same spot joined at -56.

## Classic ESP32 bench result — 2026-12-01

Target `esp32`, board `ESP32-D0WDQ6 (rev v1.0)`, 4 MB flash, MAC
`c8:c9:a3:d1:c3:04`, UART bridge `/dev/cu.wchusbserial20310`. The firmware was
the current EQIVA app; the board's original 4 MB image was backed up first and is
kept at `~/Dev/eqiva-bench/classic-esp32-original-4MB.bin`
(sha256 `7f4f1461c9a7795ba3c8909060bf67013cd31d4471367cb56b0f6ccb24a27a2b`, see
the `README.md` next to it for the restore command). It is not in `/tmp`.

- Boots clean: no Bluetooth panic, no `HLI Magic mismatch`. The EQIVA worker ran
  ("No lock registered") at 7.1 s. The PN532 errors are the absent reader.
- Setup AP: the owner's phone listed a HomeKey setup network and joined it with
  `HomeKey$123$`, portal answered at `http://192.168.4.1`. Which board that
  network came from is not established - see the correction in the access-point
  investigation below.
- Station mode verified with credentials left in NVS by the board's previous
  firmware: joined `Skynet-Machines` at RSSI -56, DHCP `10.9.30.65`.
- Cross-VLAN HTTP verified from this Mac (`10.9.1.x`): `GET /eqiva/status` ->
  200 with `registered:false`, `pollIntervalSec:300`, empty job record.
- Known defects observed: `while(true)` in `main.cpp` blocks `loop()` once the
  AP branch runs, so HomeSpan stops polling and the serial console goes quiet;
  and `/eqiva/status` reports all-zero `memory` until the first BLE job runs.

## TinyS3 control board — 2026-12-01

Bought as the control for the ProS3 question: same `esp32s3` image family, a
different S3 board with its own antenna. Unexpected Maker TinyS3,
`ESP32-S3FN8` (8 MB embedded flash, 8 MB external quad PSRAM), Wi-Fi base MAC
`f4:12:fa:4f:9b:68`, native USB only.

- **New bench config, no change to the ProS3 one:** `sdkconfig.defaults.tinys3`
  plus `with_ota_8mb.csv` (3 MB app slots). Upstream's 4 MB layout would have
  left 25 KB, which is not a margin. Build dir `build-tinys3`.
- **Size:** app `0x1ddd30` (1,957,168 B) in a `0x300000` slot, 38 % free. The
  full image, including the `spiffs.bin` web portal at `0x620000`, flashed with
  every image verified.
- **Web UI build:** the `bun install && bun run build` step that stalled earlier
  completed here, so `idf.py build` (not just `app`) is usable again. Watch for
  a recurrence.
- **USB:** macOS listed the `USB JTAG/serial debug unit` as `!registered,
  !matched` with no `/dev/cu` node until the owner allowed the device; the node
  then appeared as `/dev/cu.usbmodem2101`. Entering download mode by hand
  (BOOT + RESET) and flashing with `--before no_reset` worked, but
  `--after hard_reset` left the chip at `boot:0x0 (DOWNLOAD(USB/UART0))` /
  `waiting for download` instead of booting the app.
- **Setup AP name, from the Bluetooth MAC (Wi-Fi base + 2):** `HK_FA4F9B6A`.

## Setup access point investigation — 2026-12-01, late session

The claim under test was "the S3 boards do not produce a visible access point".
It is now split into one thing that works, one thing that fails, and one thing
that was never measured.

Confirmed:

- The TinyS3 does transmit the setup network: the owner's phone listed
  `HK_FA4F9B6A`. The "S3 radio is invisible" theory is dead.
- With the previous parameters the phone could see it but not join it:
  `HomeKey$123$` (the compiled default, `main/include/defaults.h:71`) was
  rejected. No `WIFI_EVENT_AP_STACONNECTED` ever reached the console, so no
  association completed. The failure reason was not visible at INFO level.
- Those parameters, read back from the driver, were: channel 11, 40 MHz BSS with
  the secondary channel below, `authmode=7` (WPA2/WPA3-transitional), PMF
  capable but not required, `max_connection=2`.
- The same board's passive scan hears 10 networks, all 2.4 GHz: the Skynet
  family on channels 1, 6 and 11 at -57 to -78 dBm plus one open `ESP_DE2859`.
  The receiver is fine, and a UniFi network sat at -57 dBm on the exact channel
  the access point was using.
- The access point is now configured the boring way, and verified from the
  driver rather than from the call's return value: channel 1, `second=0` (HT20,
  forced with `esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B |
  WIFI_PROTOCOL_11G)`), `authmode=3` (WPA2-PSK), PMF capable, `max_connection=4`.
  Client join and leave events are logged with their reason codes.

Not established, and recorded so they are not mistaken for evidence:

- A station on the same chip cannot associate with the chip's own soft-AP, and
  the board's own SSID never appears in its own scan results. That is consistent
  with the driver excluding its own BSS, so neither result says anything about
  whether the beacon is transmitted. The self-join experiment was a bad
  instrument; drop it.
- Which network the phone joined on the classic board earlier that day is not
  known. That board's log after an NVS erase contains only HomeSpan's
  `AUTO-START OF ACCESS POINT ENABLED...` and no access-point-start line from
  either HomeSpan or `main.cpp`.
- macOS Wi-Fi scanning is not usable evidence on this machine: 6 to 21 records
  resolving to only 3 to 4 distinct SSIDs, interface parked on channel 44
  (5 GHz), and it never listed an `HK_*` network even minutes after a phone
  listed one. `airport -s` no longer exists.

Left running for the next session: TinyS3 on `/dev/cu.usbmodem2101`, app
`0x1de400`, NVS holds no Wi-Fi credentials, so it hosts `HK_FA4F9B6A` with
`HomeKey$123$` and serves the portal at `http://192.168.4.1`.

Tooling note: an esptool failure of the form `device reports readiness to read
but returned no data` was a previous console capture still holding the port.
`lsof /dev/cu.usbmodem2101`, kill the holder, reflash.

Size cost of the temporary diagnostics: on the `esp32` target the app is
`0x1dfc80` of a `0x1e0000` partition, 896 B free, against 2,112 B without them.
With the current set (station rate forcing, power-save toggle, heap accounting)
the `esp32` target no longer links at all: `0x1e0080` against a `0x1e0000` slot,
an overflow of 128 B, reported by `app_check_size` rather than the compiler. On
the TinyS3 there is 36 % free in the slot. Removing the diagnostics is not
optional if milestone 1 is to be demonstrated on a 4 MB classic module - it is
now a build failure, not a tight fit.

Next actions, in order:

1. Join `HK_FA4F9B6A` from the phone and open `http://192.168.4.1`. If the join
   still fails, the console now prints the leave reason.
2. If the portal loads, enter `Skynet-Machines` there and check the station join,
   the lease, and `GET /eqiva/status` from the LAN.
3. Repeat on the ProS3 at the same spot; its `AUTH_EXPIRE` at -76 dBm is still
   unexplained and is now the only S3 symptom left standing.
4. Before trusting any of it for milestone 1: delete the diagnostics and fix the
   `while(true)` in `main.cpp` that freezes `loop()`, HomeSpan polling and the
   serial console while the setup access point is running.

## Station join on the S3 — 2026-12-02, first light

The access point question is closed: with WPA2-PSK, 20 MHz, channel 11 the owner's
phone listed `HK_FA4F9B6A`, joined it, and the captive portal loaded (slowly; not
yet measured). Credentials for `Skynet-Machines` were entered through that portal.

Station join then failed, and the Wi-Fi driver shows exactly where:

```
state: init -> auth
recv auth: seq=2, status=0, algo=0      access point accepts the authentication
state: auth -> assoc
recv assoc: type=0x10
state: assoc -> run                     associated
start 10s connect timer for 4 way handshake
send deauth for 4 way handshake timeout(15)
```

So this is not an association problem and not an `AUTH_EXPIRE` at the first
attempt: the board associates and then the WPA2 key exchange never completes. The
`AUTH_EXPIRE` and `ASSOC_EXPIRE` lines in the HomeSpan log are the aftermath of
that. Both S3 boards show it; the classic ESP32 at the same spot joins.

The timeout alone does not distinguish an incorrect passphrase from lost
handshake frames. Raising the runtime log level did not enable supplicant
diagnostics: this SDK separately gates them at build time with
`CONFIG_ESP_WIFI_DEBUG_PRINT`, which was off.

Instrument status: `report_sta_config()` reads the credentials the way Arduino
holds them plus the driver's station config (lengths only, never the
passphrase). Sampled 6.5 s into boot it reported `ssid_len=0 password_len=0`,
which says HomeSpan applies the stored credentials later than that, not that the
credentials are empty.

Incident, unresolved: the build that added a 9 s `vTaskDelay` inside `setup()`
plus `CONFIG_LOG_MAXIMUM_LEVEL=VERBOSE` stopped producing any output after the
ROM banner (`entry 0x403c889c`) and the USB-Serial-JTAG port went away, so
esptool could no longer reach the chip. The next build moves the sample into
`loop()` as a non-blocking one-shot and is built but not flashed. No conclusion
is drawn about the cause; the board needs a button sequence (hold BOOT, tap
RESET, release BOOT) before it can be reached again.

Recovered with that button sequence, reflashed, and the two hypotheses then
tested in order:

- The station credentials were entered again over USB with
  `scripts/eqiva_wifi.py`, bypassing the portal. The driver reported the expected
  SSID and password lengths and a WPA2-PSK minimum security threshold, but the
  timeout persisted. Lengths do not independently verify the stored key bytes
  or the authentication mode advertised by the selected AP.
- **Starting NimBLE is not necessary for the failure.** `EQIVA_BENCH_NO_BLE=1` in
  `main/EqivaController.cpp` skips `Runner::startHost()` entirely; the boot log
  confirms `bench build: NimBLE host not started`. The join still fails, in this
  run without even reaching association. NimBLE was restored after the test.

What the access point saw, from the UniFi console for `f4:12:fa:4f:9b:68`: the
access point associates the board (an AID is assigned) and a lease of
`10.9.30.144` appears against it, while **Uplink reads 0.00 B for every session**,
with the board seen at -73 dBm and -54 dBm. The board meanwhile shows the
handshake timing out and never reports an IP address. The UniFi client record
does not identify which handshake frame was lost or rejected.

At 13 s the TinyS3 reports internal heap free 98,095 B, internal+DMA free
90,307 B, largest internal block 31,744 B, internal low-water mark 64,328 B,
and PSRAM free 8,377,364 B. The sample shows no general heap exhaustion.

The first rate/power-save attempt called the driver too early and both calls
failed. The retry build confirmed `set_ps=0`, `set_protocol=0`, bitmap `0x3`
(802.11b/g only). It still failed in station-only mode: the driver tried
multiple BSSIDs, including channel 11 (`e6:38:83:17:13:a5`) and channel 1
(`9e:05:d6:10:b1:05`); later it again reported reason 15. The initial scan
was cancelled around the time the protocol setting changed.

Unknown, deliberately left unresolved: every attempt logs
`connect_op: status=0, auth=5, cipher=3`. Read as `wifi_auth_mode_t`, 5 would be
`WIFI_AUTH_WPA2_ENTERPRISE`, which contradicts everything else observed - the
station threshold is `authmode=3` (plain WPA2-PSK) and the driver does run the
PSK 4-way timer. That line comes from the net80211 layer, which is a prebuilt
binary in IDF 5.5, so the field cannot be read from source, and it is not worth
guessing at. The classic ESP32 that joins this same network cleanly was never
captured with Wi-Fi debug logging, so there is no reference value to compare
against. The native station control read `auth=3` from the official scan API,
confirming WPA2-PSK on both selected BSSIDs.

SDK check: `idf.py`, the SDK checkout tag, and the running app banner all
report ESP-IDF v5.5.5. The build cache selects `esp32s3` and `sdkconfig.tinys3`.
[Unexpected Maker's Wi-Fi stability note](https://help.unexpectedmaker.com/docs/boards/wifi-stability-issues)
documents low-channel instability on pre-2024 P4/P7 boards, particularly
with native USB and full transmit power, and recommends 15 dBm as a test.
Later revisions differ; the bench board's PCB revision is not confirmed.
On TinyS3 the driver accepted and read back 15 dBm (`tx_quarter_dbm=60`)
alongside the previous 802.11b/g and power-save-off settings. It reached
`assoc -> run` on channel 11 and started the WPA2 timer, but did not report
IPv4 during the 55 s capture. The trace did not report the same explicit
handshake-timeout reason in that capture. The app also logged repeated PN532
initialization attempts, so NFC was active in that run despite being outside
the milestone scope.

A native v5.5.5 station control then used the same saved credentials and the
same board, bypassing HomeSpan, Arduino, BLE, NFC and PSRAM. Scan found WPA2-PSK
on channel 11 at -47 dBm and channel 1 at -73 dBm. Pinned to the stronger BSSID
on channel 11, two attempts at 20 dBm failed (reasons 15 and 2, both at -46 dBm).
The first attempt at 15 dBm associated and got `10.9.30.144`. Only the app
partition was flashed; the EQIVA app was restored after the control. This
points to the vendor workaround without requiring a different SDK or a change
to the UniFi network. The firmware trial applies the limit before connecting
and uses all-channel scan, without forcing legacy rates or disabling power save.

The full firmware then applied the 15 dBm cap, completed WPA2 on channel 11
at -47 dBm, and acquired `10.9.30.144` at 8.3 s. The web server announced port
80. `GET /eqiva/status` returned HTTP 200 on the LAN, with NimBLE started and
the lock still unregistered. The temporary station/AP diagnostics, DEBUG
override, and setup-AP blocking delay were removed for the follow-up build.

The cleaned TinyS3 build was flashed unattended. It again selected channel 11,
acquired `10.9.30.144` at 8.0 s, and returned HTTP 200 on two LAN checks six
seconds apart. Its image is `0x1ddff0` bytes (38% free in the `0x300000` slot).
The cleaned classic ESP32 build also fits again: `0x1df810` bytes, leaving
2,032 B in each `0x1e0000` slot. The classic board was not reflashed in this run.

USB and boot incidents:

- A build with `CONFIG_LOG_MAXIMUM_LEVEL_VERBOSE=y` printed the ROM banner with
  `boot:0x8 (SPI_FAST_FLASH_BOOT)` twice and produced no application output at
  all, so the app died before its first log line. The ROM reported
  `Saved PC:0x4207d7ff`, which mapped to
  `std::__cxx11::basic_string::_M_append`. A saved PC is not a crash backtrace;
  neither an allocation failure nor a causal link to VERBOSE was established.
  The working bench config was restored to DEBUG.
- A later run that looked like the same failure was not: the log read
  `boot:0x3 (DOWNLOAD(USB/UART0))` and `waiting for download`. The chip was
  sitting in the ROM loader, not crashing. Cause was my own flag choice:
  `--after hard_reset` on a board with only native USB-Serial-JTAG leaves
  download mode latched, so the app never runs after the flash. The correct
  flag on this board is `--after watchdog_reset`, which is what every successful
  run today used. The `Saved PC` there, `r_lld_adv_ext_pkt_prepare_set_hack`, is
  the BLE controller's code - it is simply where the chip was when the BOOT/RESET
  sequence reset it.

Recovery rule: the button sequence (hold BOOT, tap RESET, release BOOT) is only
needed when the application never starts, because that also takes the serial
port down. Once the chip is in the loader, flash with `--before no_reset --after
watchdog_reset` and no button press is needed again.

## First BLE sessions on hardware — 2026-12-02, TinyS3

The first `POST /eqiva/pair` on the bench board failed at `Stage::Radio` with
`radio-unavailable`, which meant no BLE session had ever run. Three defects were
found by measurement; all three are now fixed and re-measured.

**1. The NimBLE host task drained its event queue without running the events**
(`components/eqiva_ble/src/runner.cpp`). Its loop was
`ble_npl_eventq_get(dflt, FOREVER);` and discarded the result, so every event -
including the host's own start event - was removed from the queue and dropped on
the floor. Evidence, in order:

```
[1371][I][BLE_INIT] BT controller compile version [51d9dfd]      ← controller init ran
[1409][I][EqivaBle] NimBLE port initialised, bt_controller_status=2   ← 2 = ENABLED
[4411][E][EqivaBle] never synced after 3000 ms; bt_controller_status=2 ble_hs_synced=0 nimble_host_task=present
[5412][E][EqivaBle] ble_hs_start() on the host task: ran=0        ← probe event never ran
```

`bt_controller_status=2` is `ESP_BT_CONTROLLER_STATUS_ENABLED` (enum is
idle=0, inited=1, enabled=2), so the radio was fine; a probe event posted to the
default queue never executed, which localised the fault to the host task loop
rather than the controller or coexistence. Fix: the task body is now
`nimble_port_run()`, which dequeues *and runs* each event. After the fix:

```
[1415][I][EqivaBle] NimBLE host synced with the controller
[9497][W][EqivaBle] ff:ff:ff:ff:ff:ff not seen within 5000 ms
[9499][I][EqivaBle] status ff:ff:ff:ff:ff:ff -> scan/peer-not-found total=5003ms ...
```

The diagnostic probe was removed after use; the sync-wait and the
`bt_controller_status`/`ble_hs_synced`/task-presence error line stay, because a
session that fails at `Stage::Radio` is otherwise unexplainable from the console.

**2. `EqivaStore` could not delete a record.** `LockRecord` default-initialises
`magic`/`version`, and `valid()` tests only those two fields, so the
`m_records[index] = LockRecord{}` used by `discard()`, `remove()` and
`compactLocked()` produced a record that still read as stored. Consequences
measured on the bench: a registration interrupted by a board reset stayed in NVS
across reboots and drove a 5-second scan at `ff:ff:ff:ff:ff:ff` on every poll
tick; `forget` reported success while `lockCount()` stayed at 1; and a fourth
aborted staging would have found no free slot. Fix: `LockRecord::clear()` zeroes
the magic (and the key material), and every removal path uses it. Verified: after
a failed pair the record is dropped in place, and after a reboot the boot log
lists no lock at all.

**3. `/eqiva/status` lied after a reboot.** The snapshot's record fields were
only refreshed by a pairing, so a board with a credential in NVS reported
`registered:false`, and `workerLoop()` gates its poll timer on that same field -
so it also never polled. Fix: refresh at `begin()` and after every job; also
clear the pairing fields when no record is found, and refresh right after a
pending credential is staged so an in-flight pairing shows `pendingPairing:true`
instead of looking idle.

New endpoint for the bench: `POST /eqiva/forget {"confirm":true}` erases the
stored records and credentials (a bare `POST` is refused, because it un-pairs the
door). Verified:

```
$ curl -X POST -d '{}' -H 'Content-Type: application/json' .../eqiva/forget
{"success":false,"error":"Pass \"confirm\":true to erase the stored lock credential"}
$ curl -X POST -d '{"confirm":true}' -H 'Content-Type: application/json' .../eqiva/forget
{"success":true,"registered":false}
```

Also corrected in the bench scripts: the endpoints parse their body as JSON, so
the form-encoded `-d` examples in `BENCH.md` were answered with 400 "Failed to
parse JSON body" - that looked like a rejected Key Card and was only a content
problem. `scripts/eqiva_console.py` also used to close and reopen the port every
20 seconds, and each reopen put a reset edge on EN (`rst:0x15
(USB_UART_CHIP_RESET)`), which rebooted the board in the middle of a pairing; it
now holds one handle for the whole capture.

What is proven by this session: NimBLE host up and synced, scan started and
timed out cleanly, per-stage timing line emitted, credential staging and
rollback correct, and internal heap/stack sampled after a session
(`internalFree≈67.5 KB`, `largest≈31 KB`, `lowWater≈39.8 KB`, worker stack
high-water ≈12 KB bytes). What is still not proven: anything that needs a real
lock - discovery, subscribe, session init, command, and a verified terminal
state.

## First attempts against real locks — 2026-12-02, subscribe stage

Two real Key Cards parsed correctly and the payload format is now confirmed:
`M<12 hex address>K<32 hex card key><10 char serial>`, the serial being of the
form `AAA0000000`. The short code printed under the QR in the eQ-3 app is that
serial **alone**, with no card key in it, so it cannot be paired with - the first
two attempts failed on that, in the script, not on the radio.

With a real card in hand, the session got further than any bench run and stopped
in one place:

```
[61723][I][EqivaCtrl] Queuing registration for 00:1a:22:18:44:e2
[67368][I][EqivaBle] chr def=1040 val=1041 props=0x0a uuid=3141dd40-15db-11e6-a24b-0002a5d5c51b
[67518][I][EqivaBle] chr def=1056 val=1057 props=0x1a uuid=359d4820-15db-11e6-82bd-0002a5d5c51b
[67818][I][EqivaBle] dsc handle=1072 uuid=0x2902
[68018][W][EqivaBle] lock refused the CCCD write at handle 1072: GATT status 261
[69068][I][EqivaBle] link closed, reason=526 (0x20e)
[69069][I][EqivaBle] pair 00:1a:22:18:44:e2 -> subscribe/subscribe-failed total=7336ms
                      scan=3941ms connect=1194ms discover=849ms sub=0ms
```

Confirmed by this: scan finds the lock, the link comes up, and the EQIVA service
plus **both** characteristics are discovered - write `3141dd40…` at value handle
1041 (properties 0x0a = read|write) and notify `359d4820…` at value handle 1057
(properties 0x1a = read|write|notify). The lock's ATT table therefore matches
what the reference implementations assume.

Confirmed failure: the notify characteristic has a client config descriptor
(0x2902, handle 1072) but the lock answers a GATT Write Request to it with
GATT status 261 = 0x105 = `ATT_INSUFFICIENT_AUTHEN`, and then closes the link
with GAP reason 0x20e = `BLE_HS_HCI_ERR(BLE_ERR_CONN_REJ_SECURITY)`. That reason
code is not an incidental teardown: it is "connection rejected for security
reasons", so the lock objects to the unauthenticated write and hangs up.

Unknown, and the next bench round decides it: whether the lock notifies without
that CCCD write. Nothing in the evidence so far shows a notification ever
arriving, and nothing excludes it.

What the reference does, read after the fact (`eqiva-esp/components/eqiva_key_ble`,
GPLv3, behavioural reference only - no code taken): inside
`ESP_GATTC_SEARCH_CMPL_EVT` it calls `esp_ble_gattc_register_for_notify()` and
then, on the next line, `init()`, which starts the nonce exchange. It never
waits for, inspects, or even handles the registration callback - the handler
labelled `ESP_GATTC_SEARCH_RES_EVT` is commented as the register-for-notify case
and does nothing. A working client therefore does not depend on that write
succeeding. NimBLE agrees with this on the delivery side: an incoming ATT Handle
Notification goes to the application through `ble_att_svr_rx_notify` →
`ble_gap_notify_rx_event` with no prior local registration while `BLE_SM_LVL` is
0, and `ble_gattc_register_for_notification()` is only a helper that discovers
descriptors and writes the CCCD for you.

Changes made as a result, all measurement-shaped rather than speculative:

- `subscribe()` no longer treats a refused CCCD as fatal. It logs which of the
  four distinct faults occurred (call refused, no reply, lock refused, no CCCD
  at all), distinguishes `Timeout` from `SubscribeFailed` so a lock that hangs up
  mid-ATT is not mistaken for one that rejects the write, and continues into the
  session if the link is still up. The session stage then answers the real
  question, as `init()` does in the reference.
- `cccdMode` (`write` | `skip`), settable over `/eqiva/settings`, for the one
  experiment that separates "the lock notifies anyway" from "it never does":
  `skip` sends nothing but service and characteristic discovery, so any
  notification received is unprompted.
- A notification counter per session (`notify=N` on the summary line,
  `lastJob.notifyFragments` in `/eqiva/status`), because a count, not a log
  pattern, is what decides that experiment.
- A diagnostic read of the notify characteristic in `skip` mode. Its properties
  allow read; if it answers with the lock's message, a value-polling path exists,
  and if it answers empty or refuses, that option is closed with evidence.
- Disconnect reason logged at INFO with its name, and GATT statuses named
  (`ATT_INSUFFICIENT_AUTHEN` rather than 261), because the difference between
  "the lock rejected this attribute" and "the lock rejected us" is the whole
  diagnosis.

Also fixed while reading the run: `pair-eq3.sh` classified every failure with a
pending record as `UNKNOWN … do not pair again`, which was wrong. The worker
discards the pending record for any failure before the command stage, and it
publishes the error a few milliseconds before that discard, so the 2-second poll
regularly caught the in-between state and talked the operator out of the retry
that was correct. The script now re-reads once and reports `FAIL` (nothing
stored, no user slot taken, re-press and rerun) unless the failure is at
`stage=command`, which is the only case where a retry really would burn a second
user slot.

## First registered lock — 2026-12-02, the CCCD experiment settled it

The experiment answered the question it was built for. With `cccdMode=skip` the
session touched nothing but service and characteristic discovery, and the lock
replied anyway:

```
[250269][W][EqivaBle] CCCD mode=skip: not touching handle 0x2902, checking whether the lock notifies anyway
[250469][I][EqivaBle] notify characteristic read returned 16 bytes: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
[250669][I][EqivaBle] notify +16 bytes, status=0x80, total=1
[250869][I][EqivaBle] notify +16 bytes, status=0x80, total=2
[251269][I][EqivaBle] notify +16 bytes, status=0x80, total=3
[251469][I][EqivaBle] notify +16 bytes, status=0x80, total=4
[251669][I][EqivaBle] notify +16 bytes, status=0x80, total=5
[251918][I][EqivaBle] link closed, reason=526 (0x20e rejected for security reasons)
[257670][W][EqivaBle] pairing accepted, user name not confirmed
[257672][I][EqivaBle] pair 00:1a:22:18:44:e2 -> close/ok total=10820ms scan=1255ms connect=1212ms
                      discover=949ms sub=201ms init=199ms action=6602ms rssi=-57 notify=5 cccd=skip
[257677][I][EqivaStore] Lock 0 registered: user id 4, credential confirmed
```

Proven by this: the lock sends its answers as plain ATT Handle Notifications with
no CCCD write at all - five in one session, each a complete single fragment
(status byte 0x80: first fragment, zero remaining). Registration was accepted,
the lock assigned user id 4, the credential passed the confirmation rule, and the
vendor app on the phone listed a new user for the lock, which is independent
evidence that a user really was created. The lock beeped at the door.

That closes the previous session's failure: the CCCD write was not a harmless
extra step, it is the one ATT operation that makes this lock hang up
(`ATT_INSUFFICIENT_AUTHEN`, then GAP reason 0x20e). `CccdMode::Skip` is now the
default; `write` remains selectable for other lock models.

Also closed off: the notify characteristic's value is readable but all zeros, so
it carries no message and value polling is not a fallback. Notifications are the
only reply channel on this lock.

Not yet proven, and it is the next thing the board will show by itself: whether
that credential authenticates in a fresh session, i.e. a status read with user id
4. The pairing answer authenticating under the new key is strong evidence the
crypto is right, but the first independent authenticated session is the actual
test.

Two defects this log exposes, both fixed in the next build:

- The session kept waiting for six seconds after the lock had already closed the
  link. `waitEvent()` now returns `LinkLost` as soon as the link is gone, instead
  of spending the message budget and reporting a timeout.
- The log counted notifications but did not say which messages they were, which
  is why the six seconds were hard to read. Both directions are now named
  (`-> USER_NAME_SET`, `<- CONNECTION_INFO (0x03) 9 byte(s) secure`).

Follow-up that this log created: the user-name step died with the link, so the
lock lists the credential as an unnamed `user 4` rather than `ESP_HOMEKIT`. The
name has to be settable in a later session using the credential that now exists.

## Motion measured — 2026-12-02, the lock is slow and the code was too impatient

With the credential working, `act-eq3.sh u` and `l` moved the bolt and reported
`unlocked` / `locked`, and the credential survived both an unplug and an app-only
re-flash (`registered:true credentialConfirmed:true userId:4` straight after
boot). The session archive then showed the next defect, which is about waiting,
not about radio:

```
reconcile  close/ok          locked    6843ms  scan 3461 conn 1131 disc 599 sub 552 init 149 act    2
reconcile  close/ok          unlocked  7146ms  scan 2459 conn 1135 disc 749 sub 201 init 199 act 1452
reconcile  command/timeout   moving   18496ms  scan 4461 conn 6134 disc 799 sub 201 init 199 act    2
reconcile  command/timeout   moving    9846ms  scan    7 conn 1288 disc 849 sub 452 init 348 act    2
```

In both failures the recorded stage timings add up to roughly 3.6 s while the
total is 9.8 s and 18.5 s. The missing ~6 s is exactly one `messageMs` budget:
`waitEvent()` was called once after the command, heard nothing, and the actuation
was reported as failed. The operator saw the bolt start moving 5–15 s after the
command, and the lock sends no status of its own while the motor runs. So the
timeout was a property of our waiting, not of the lock, and the HomeKit state was
left sitting at `unlocking` for a lock that was already unlocked.

Fixed in `b4bf191`:

- After a command, a quiet window is closed by sending another `STATUS_REQUEST`
  and keeping the loop going until a terminal position or the action budget. Only
  a link or protocol error ends the session early; silence no longer does.
- The budget is split instead of shared: `statusMs` 12 s for a read that only
  asks, `actionMs` 60 s for one that starts the motor.
- A job that ends without a terminal position schedules a follow-up read after
  5 s, at most six, so the published state converges on the bolt instead of
  waiting out the 300 s poll. `/eqiva/status` shows the countdown as
  `followUpInMs`.
- `CccdMode::Skip` is the built-in default, and the probe read of the notify
  characteristic is gone: it had answered its question (sixteen zero bytes) and
  cost 201 ms per session. `subscribe` now measures 0 ms and sessions still
  receive their three notifications.

Also worth keeping from the archive: scan time is the variable part of a session
(7–4461 ms) and connect is the second (1.1–6.1 s); a `scan/peer-not-found`
immediately after a successful session is the lock not advertising for a while
after being connected, so commands need ~10 s of spacing. Ten sessions of that
set left internal low water unmoved at 39,828 B and worker stack free between
11,636 and 11,876 bytes of a 16,384-byte stack.

One naming correction came out of reading the memory figures: the stack field was
called `workerStackFreeWords`, but ESP-IDF's `uxTaskGetStackHighWaterMark()`
returns bytes, and the numbers were being recorded as bytes all along. It is now
`workerStackFreeBytes`.

## The board locked the door by itself — 2026-12-02, found, switched off, and owned

Reported at the door: the bolt locked itself twice, about a minute after the
owner had unlocked it by hand. It was the board. This is the archived evidence,
one boot of the board, from `lastJob` snapshots:

```
11:14:06  jobs=1  trigger=reconcile  stage=close/ok  lock=unlocked  act=3
11:14:22  jobs=2  trigger=reconcile  stage=close/ok  lock=locked    act=7603
```

`applyResult()` is what increments `jobsRun`, and a reconcile that decides to
actuate calls it twice - once for its read, once for its command - so those two
rows are **one job**: read the bolt (unlocked), decide it was not where it should
be, run the motor for 7.6 s, report locked. Nothing else was in flight.

The mechanism is inherited, not EQIVA-specific, and it was never reviewed:

- `LockManager`'s constructor initialises current **and target** state to LOCKED.
- `LockManager::begin()` publishes an `HW_ACTION` carrying that target state.
- `EqivaController::begin()` subscribes to `HW_ACTION` and turns any such message
  into a reconcile job.
- Reconcile means: read, and if the read disagrees with the target, command.
- `main.cpp` starts the controller before the lock manager, so the boot
  notification is never missed.

Consequence: **every board restart with the bolt unlocked ends with a lock
command about twenty seconds later.** The board restarts on every flash, every
time the serial console opens (the S3's USB-Serial-JTAG ties DTR to IO0), and on
any watchdog. "About a minute after I unlocked it" is the Wi-Fi bring-up plus the
scan and connect of the session, and that is why it looked like the lock's own
behaviour rather than ours.

Two further auto-lock paths live in the same layer: the momentary-unlock timer,
whose callback calls `setTargetState(LOCKED, INTERNAL)` (off by default,
`GPIO_ACTION_MOMENTARY_STATE = M_DISABLED`, but its timeout default is 5000 ms,
so one web-UI setting turns it into a re-lock every five seconds), and an NFC tap
under `lockAlwaysLock`.

The fix is a named switch that ships off, rather than a patch that makes the
behaviour less likely. `EqivaStore::Settings::autoActuation` defaults to 0, and
the `HW_ACTION` subscriber now splits in two: a target-state broadcast from the
lock layer always buys a fresh read of the truth, and it only becomes a command
when an owner has turned the flag on. The refusal is logged
(`Lock layer asked for locked; auto-actuation is off, so this is a read, not a
command`), the policy is logged at every boot, and `/eqiva/status` reports it as
`autoActuation` with the bench line ending `auto=off`.

Honest limit of that gate: `LockManager` labels the source of every published
action `INTERNAL`, so the origin cannot be recovered from the payload, and with
the flag off a HomeKit-originated target state is refused too. Milestone 2 has to
carry the real source through `setTargetState` so HomeKit can be allowed while
the boot notification and the timer stay forbidden. Until then, an explicit
`POST /eqiva/action` is the only path that commands the bolt, which for
milestone 1 is exactly what is wanted.

Two defects this exposed in the bench itself, both fixed in the same commit:

- `act-eq3.sh` decided PASS or FAIL from whatever `lastJob` happened to be
  current. The status read at 11:14 printed `PASS status read complete: lock
  reported locked` about a job it had not asked for - the boot reconcile's
  actuation. It now checks the job's trigger and says when a job in flight is not
  its own.
- Follow-up reads were scheduled even for a session that never reached the lock,
  so an unreachable lock was retried every five seconds: two consecutive 17.6 s
  sessions of pure scanning in the console log. A session that failed at radio,
  scan or connect says nothing about the bolt and now schedules nothing.

## Registering a lock from a phone — 2026-12-02, and a flashing trap

The owner asked whether pairing can be done entirely from a phone, ideally on the
captive portal page straight after joining the board's access point, by
photographing the Key Card QR. Two questions had to be answered before any code:
where the QR is decoded, and whether the board even serves the pairing endpoints
in access-point mode.

**Where the QR is decoded: the phone.** Decoding on the board is possible on this
hardware — the TinyS3 really does have PSRAM (`Found 8MB PSRAM device`, and
`/eqiva/status` has reported 8.4 MB free heap) — and it is still the wrong
choice:

- an iPhone hands back a 4032x3004 photo of 3-8 MB, roughly half the time as
  **HEIC**, which nothing in ESP-IDF decodes, and the ROM JPEG path cannot
  downscale, so the board would have to buffer and expand a full-resolution
  image;
- there is no QR decoder in ESP-IDF, so one would have to be imported anyway;
- the upload is megabytes per attempt to a device that is at the same moment
  holding an access point, serving the SPA and driving BLE.

**The browser rule that decides the shape of the UI.** `getUserMedia()` is only
available in a secure context, and the portal is plain `http://192.168.4.1`, so a
live viewfinder is impossible there without a certificate the phone will accept -
not worth it. What works over plain HTTP on iOS and Android is a file input with
`capture="environment"`: the phone's own camera sheet opens, and the page gets a
photo. So the flow is photo-in, text-out, and the browser rasterising the photo
also solves HEIC for free. jsQR is vendored as a dependency (the installed `jsqr`
package reports **Apache-2.0**, not ISC as first assumed), about 46 kB gzipped,
in a littlefs partition of 1.75 MB that was holding 105 kB.

**What was actually missing, and had nothing to do with the camera.**
`WebServerManager::startServer` chooses the route table by Wi-Fi mode
(`main/WebServerManager.cpp:340`), and `setupCaptivePortalRoutes()` registered no
`/eqiva/*` at all: pairing from the portal was a 404. Five routes added, the same
handlers as the LAN table so there is one behaviour and one set of checks;
`max_uri_handlers` is 32 and the captive table now uses 15.

`POST /eqiva/pair` also learned to say *why* a code was refused. It previously
answered `Key Card rejected or worker queue full` for everything, which tells a
phone nothing about a blurred photo. The handler now runs `eqiva::parseKeyCard`
first and returns its message, and returns the address-refusal explicitly.
Measured on hardware:

```
{"success":false,"error":"Unrecognised code. Use the full Key Card payload (M<12 hex>K<32 hex><serial>) or the 32-character card key."}
{"success":false,"error":"That code carries a card key but no lock address; pairing on it could register the wrong door"}
```

and `counters.jobsRun` stayed where it was, i.e. no radio work for a bad code.

**The client-side parser is a preview, not a gate.** `data/src/lib/utils/keyCard.ts`
mirrors `components/eqiva/src/key_card.cpp` so the phone can say "that is the
short code printed under the QR" before sending, and can show the address and
serial it is about to register. The board remains the authority; the parser in the
SPA has no authority at all. Its messages were checked against the real card and
the malformed variants with a bun script; one wrong explanation was caught this
way (`hello world` was being called a serial, so the serial shape is now
`AAA0000000`, matching both cards seen so far).

### The trap: `idf.py app` does not deliver web changes

Every flash today used:

```sh
idf.py -B build-tinys3 -D SDKCONFIG=sdkconfig.tinys3 app
python -m esptool ... write_flash @app-flash_args
```

`app-flash_args` contains **only** `0x20000 HomeKey-ESP32.bin`. The littlefs
image is in `flash_args` (`0x620000 spiffs.bin`), which that command never
reads. Worse, the `app` target does not build the filesystem image at all, so
`build-tinys3/spiffs.bin` kept a 2026-12-01 22:01 timestamp through several
builds: the board had been running yesterday's web UI all day, with no EQIVA
page, while the source tree had one. `idf.py build` (not `app`) runs the `webui`
target - `bun install && bun run build` - and regenerates the image.

This is now a script: **`./scripts/flash-eq3.sh`**. It builds with `idf.py build`
(not `app`), takes the offsets and file names from the build's own `flash_args`
(the three bench boards use three partition tables), flashes app plus filesystem
with `--after watchdog_reset`, and verifies **cold**, before touching a port:

- `spiffs.bin` must be newer than `data/src`, `data/index.html`,
  `data/package.json`, `data/bun.lock` - the trap above, caught by mtime;
- the asset names inside `spiffs.bin` must equal the names in `data/dist/assets`,
  which is what a skipped `bun run build` step looks like;
- the `index.html.gz` inside the image must reference only assets the image
  actually holds - a page pointing at a file that is not there is a blank screen
  on a phone, and nothing in the build log says so.

All three were exercised on purpose: touching a `.svelte` file produced
`STALE IMAGE … not writing it`; adding a stray `zzz-probe.js.gz` to `data/dist`
produced `IMAGE/DIST MISMATCH`; a healthy image prints its index references and
the file count. `--verify` runs the cold checks and opens no port.

What the script deliberately does **not** do: no HTTP request to the board, no
address discovery, no assumption that the board has Wi-Fi or that the host doing
the flashing can route to it. The only claim it makes about the board is
esptool's own readback digest:

```
Wrote 1965344 bytes (1270648 compressed) at 0x00020000 … Hash of data verified.
Wrote 1835008 bytes (161890 compressed)  at 0x00620000 … Hash of data verified.
```

Whether the board is reachable and what it is serving is a different question
with different prerequisites, so it stays a separate, deliberate command:
`./scripts/status-eq3.sh`.

Two things the script had to work around, recorded so the next script does not
rediscover them: after an activation `idf.py` and `esptool.py` are **shell
aliases or functions**, not commands, so a script must call
`$IDF_PYTHON_ENV_PATH/bin/python $IDF_PATH/tools/idf.py` directly; and the
activation script's `-e` form prints `PATH=…` and `SYSTEM_PATH=…` separately, so
exporting only the first leaves `/usr/bin` off the PATH.

Asset names change on every commit because the bundle embeds
`git rev-parse --short=16 HEAD` as `__VERSION__`, which makes them good for
comparing one artifact against another and useless as an expected value.

`svelte-check` has 11 pre-existing errors in six upstream files (`misc`, `mqtt`,
`actions`, `index` routes, `ws.js`, `LogViewer.svelte`); none in the EQIVA files.
Check with `cd data && bun run check` and compare against that baseline.

Not yet measured: everything about this path that involves the radio. Pairing
from the portal means BLE while the access point is up, on one shared S3 radio,
with the AP pinned to channel 11 11b/g by the earlier boot fix. BENCH check 12
and the access-point row of the connection-strategy table cover it.

## Running with no NFC reader — 2026-12-02, and a safety gate that had to get narrower

`nfcReaderType` gained `3 = none`, which is what the owner wants for the EQIVA
build: no reader hardware, the lock operated from the Apple Home app only.
`NFC_NONE` rather than `NONE` because `ReaderType` is an unscoped enum in the
global namespace. The constructor returns before acquiring the SPI/I2C pins -
claiming pins nothing will use removes them from the rest of the board - and
before the `HK_INTERNAL_EVENT` subscription, whose only work is rebuilding the
reader's ECP data and dropping the NFC auth cache. `begin()` logs one line and
returns true: no reader is a configuration, not a fault, so no retry task and no
`Error establishing PN532 connection` every five seconds, which is what the bench
board has been printing all day. Misc saves reboot anyway, so `check_pin_reassignment`
lets the NFC pin keys through when the reader is none - refusing a change to pins
the board will never claim is refusing a change it will not use. The web UI hides
the preset dropdown, the four pin fields, IRQ/VEN and the fast-polling toggle
under it, and `HKInfo` says "Not configured" instead of "Disconnected".

**The part that was actually broken.** Asking for "HomeKit only" showed that
HomeKit could not actuate at all with `autoActuation` off. `LockManager::setTargetState`
stamped every `HW_ACTION` publish with `source = INTERNAL`, so a Home app button
press was indistinguishable from the boot notification and the momentary re-lock
timer, and the gate added in the previous section had to refuse the three of them
as a group. It now forwards the real source and the gate moved to what is unsafe:

| target state from | `autoActuation` off | on |
| --- | --- | --- |
| Home app, NFC tag, MQTT, `/eqiva/action` | actuates | actuates |
| boot notification, momentary re-lock timer | read only | actuates |

`overrideState` still stamps `INTERNAL` on purpose: it reports state rather than
asking for motion, and `HomeKitLock::LockMechanismService`'s constructor publishes
an override at startup carrying `targetState=LOCKED` - the exact message that must
never reach a motor. Lock-reported updates arrive over `LOCK_UPDATE_STATE`, which
publishes no `HW_ACTION`, so a state we read cannot loop back into a command.
Measured after flashing: the boot refusal is unchanged and now names the asker -

```
[4499][W][EqivaCtrl] the lock layer itself asked for locked; auto-actuation is off, so this is a read, not a command
```

The `None` path itself is compiled and flashed but not yet exercised: the stored
config still says `NFC reader type: PN532 (SPI) (0)`, which is the proof the
change is additive. BENCH check 13. A Home app press with auto-actuation off is
check 14 and needs the board paired into Home.

### "Reset Lock" in Quick Actions

The owner wanted the board's forget endpoint as a button next to Reboot / Start AP
/ Reset HomeKit / Reset WiFi. The endpoint already existed and is registered in
both route tables, so this is UI: Misc -> Quick Actions -> **Reset Lock**, which
calls `POST /eqiva/forget {"confirm":true}`.

Two decisions in it worth keeping:

- It reads `GET /eqiva/status` **first** and puts the answer in the confirmation -
  `Forget 00:1A:22:18:44:E2, user 4?` - because the address is the only evidence
  on screen that this is the right door, and if nothing is registered there is
  nothing to confirm. One request on a deliberate click, no polling.
- The confirmation says what the button does *not* do. **There is no lock-side
  un-pair.** No message in the known EQIVA set deletes a user, so the board
  erases its credential and the lock keeps the slot it handed out until a user is
  removed in the vendor app, against a lock that has few slots. The pairing is
  half-gone in a way that is invisible unless it is written down, which is also
  why a note sits under the buttons distinguishing Reset Lock from Reset HomeKit.
  Added to the protocol open questions.

Verified: `bun run build` succeeds, `svelte-check` still reports 11 pre-existing
errors in six upstream files and none in the touched ones, the regenerated image
is cold-verified and written (`components-BScFqT36.js`, `Hash of data verified`).
No browser is available to this agent, so the button has not been seen rendering;
what is proven is that the bundle carrying it is on the board.

### A wart in `flash-eq3.sh --web-only`, fixed

`--web-only` skipped the build and wrote the `spiffs.bin` already on disk, which
after a web-only change means writing the *previous* bundle - and the freshness
check then correctly refused, so the mode could not do the one thing it is for.
The build now always runs; the mode selects which partitions get written. An
up-to-date tree rebuilds in seconds, and that run is what put the button on the
board:

```
building tinys3 (log: /tmp/eqiva/tinys3_build.log)
image verified offline:
  index.html.gz -> components-BScFqT36.js ...
flashing to /dev/cu.usbmodem2101: 0x620000 spiffs.bin
Wrote 1835008 bytes (162858 compressed) at 0x00620000 in 9.1 seconds
```

## Pairing from a phone, part two — 2026-12-02, the assistant window and a catch-all that was eating the URL

The owner walked the whole flow on an iPhone: **Reset Lock**, **Reset WiFi**, then
re-onboarded and tried to register from the access point. Three findings, one of
them a real routing bug.

**iOS's captive window is not a browser.** The portal page is presented inside the
Captive Network Assistant. Pressing **Scan Key Card** there closed the window and
the phone rejoined the home access point immediately, so the photo never reached
the page. The identical control in Safari, on the same access point, worked first
time. The mechanism is not established - the assistant cannot host the system
camera sheet, and iOS leaves an internet-less network on its own - and the
conclusion does not depend on which it is: **no camera work inside the assistant.**
The markup was not the problem; the card was already outside the config `<form>`,
so it was not a stray submit.

**`/eqiva` did not exist on the access point.** The AP route table ends with:

```c
// Catch-all redirect to captive portal (must be last)
{"/*", HTTP_GET, handleCaptivePortal, this}
```

and `handleCaptivePortal` answers `302 -> /captive-portal`. So every path that was
not explicitly listed - including `/eqiva` - was redirected to the portal. The
pairing page was unreachable from the access point whether typed or linked, and
the only reason the owner got it to work at all is that the card was embedded in
the portal page. Fixed by listing `/eqiva` against `handleRootOrHash` before the
catch-all: the SPA routes the path itself, same as the portal entry.

**So the concerns are separated, as the owner proposed.** The portal does Wi-Fi and
nothing else: the pairing card is gone from it, replaced by a line pointing at
`http://<whoever-served-this>/eqiva` for Safari, the host taken from the page so it
is the AP address on the AP and the LAN address elsewhere. After a successful join
the post-save screen spells out the handoff - the board reboots, the AP disappears,
the phone goes home, and pairing continues at `http://<the-ip-just-printed>/eqiva`
in Safari. On the home network, opening the bare address now lands on the pairing
page when nothing is registered: `routes/hooks.ts` asks `/eqiva/status` alongside
the dashboard payload and `throw navigate('/eqiva')` only on a definite
`registered:false`. Three states, deliberately: paired, definitely-not-paired, and
"could not ask" - the last one keeps the dashboard, and the question is bounded by
1.5 s so a board without the EQIVA controller cannot stall the page.

No QR code for the handoff URL: the phone that has to open the page is the phone
holding the screen, and a decoder (jsQR) is not an encoder. An encoder for a page
nobody can scan from their own device is 20 kB of dependency for nothing.

**On the access point taking about a minute to appear.** Not measured here - the
console capture was interrupted. What the code says: **Reset WiFi** is
`GET /reset_wifi_cred`, whose handler answers JSON and then calls
`homeSpan.processSerialCommand("X")`, HomeSpan's erase-and-restart. So the AP is not
started by the button at all: it is whatever HomeSpan brings up at boot once no
station credentials exist, after a full reboot and HomeSpan's own startup. That is
boot latency, not our sequencing, and it is worth a real timestamped log if it
bothers anyone.

**Consequence for the bench: the credential is gone.** **Reset Lock** was used on
purpose, so `registered`/`credentialConfirmed` are false on the bench board and
everything that depends on the user-4 credential (BENCH 2-9, the timing table, the
soak) needs a re-pairing. The lock still holds that user slot: there is no
lock-side delete.

Web side verified: `bun run build` succeeds, `svelte-check` unchanged at 11
pre-existing errors in six upstream files, nothing new in the touched files. The
SPA has still never been seen rendering - no browser is available to this agent -
and the route-table change is C++, so it needs the app partition, not just the web
one.

## `Misc -> Start AP` also blew the stack of the task that runs it — 2026-12-02

After the shutdown race above was fixed, the same test got further and died differently.
The access point came up, then:

```
[38827][I][Main] Setup access point HK_FA4F9B6A at 192.168.4.1
[38829][I][Main] AP state (at start): mode=3 channel=6+0 proto=0x03 clients=0 tx=60 quarter-dBm

***ERROR*** A stack overflow in task hs_cmd has been detected.
Backtrace: ... |<-CORRUPTED
Rebooting...
```

`hs_cmd` is not a HomeSpan task — it is ours: `WebServerManager::handleStartConfigAP`
creates `xTaskCreate(run, "hs_cmd", 4096, NULL, 5, nullptr)` and runs
`homeSpan.processSerialCommand("A")` on it, and HomeSpan calls `HomeKitLock::apStarted()`
back on that same 4 KB stack. Parsing a command fits in 4 KB; what the callback does does
not: a channel scan, `WiFi.softAP()`, the captive DNS server, a DHCP option, the state
dump and a web server restart. Fixed by moving that work into `start_setup_ap()`, its own
task with 8 KB, guarded by `apStartInProgress` so two requests cannot interleave.

Why it is worth the noise: this is the failure behind "sometimes the access point does not
come up". It *did* come up, printed its state, and only then took the board with it, so
from the phone it looked like the network briefly existed and vanished.

## `Misc -> Start AP` reset the board: `end()` deleted a task that was already going away — 2026-12-02

Reproduced on the bench over the serial console, with the request coming from the LAN:

```
[19019][W][HomeKitBridge] Wi-Fi disconnected: 8 (ASSOC_LEAVE)
[19022][I][WebServerManager] Ending WebServerManager...
[19123][I][WebServerManager] HTTP Server stopped!
[20124][W][WebServerManager] ws_send_task did not exit in time; forcing deletion
Guru Meditation Error: Core  0 panic'ed (LoadProhibited). Exception was unhandled.
EXCVADDR: 0x00000004
```

Decoded with `xtensa-esp32s3-elf-addr2line -f -C -e build-tinys3/HomeKey-ESP32.elf`:

```
uxListRemove                freertos/FreeRTOS-Kernel/list.c:216
vTaskDelete                 freertos/FreeRTOS-Kernel/tasks.c:1358
WebServerManager::end()     main/WebServerManager.cpp:392
main.cpp:331                (the access-point branch of the Wi-Fi callback)
HomeKitLock::apStarted()    main/HomeKitLock.cpp:437
Span::processSerialCommand  components/HomeSpan/upstream/src/HomeSpan.cpp:943
WebServerManager::handleStartConfigAP(...) task
```

So the fault is the **forced** `vTaskDelete(m_wsTaskHandle)` in `WebServerManager::end()`.
`ws_send_task` deletes *itself* when it reads the shutdown sentinel
(`xTaskNotifyGive` then `vTaskDelete(NULL)`), while `end()` waits one second on a
notification and then deletes the same handle. Either the task is already gone — deleting
a dead handle faults in `uxListRemove` — or it is blocked inside
`httpd_ws_send_frame_async` on a server that `end()` has just stopped, which is worse.
This was latent in the upstream shutdown path; it became a live problem because the
access-point shutdown now also restarts the web server (`ap_off_task` calls `end();
begin();`), and because it is now reached in the middle of onboarding rather than only
when someone presses a button.

Fixed by making the retirement cooperative rather than forced:

- `m_wsTaskGone` (atomic) is set by `ws_send_task` **before** it deletes itself;
- `end()` sends the sentinel, waits up to 3 s for that flag, and if the task has not
  retired it **leaves the task and its queue alive** instead of deleting them, with a
  warning. A leaked stack is survivable; a reset board in the middle of registering a
  lock is not;
- the status timer is stopped *first*, since it is what feeds the queue — stopping it
  after the send task lets new frames arrive while that task is being retired;
- `ap_off_task` waits 2 s before taking the web server down, because the request that
  asked for the shutdown (`/join`, or the first arrival at the home-network address) is
  still being served by that same server.

Also learned the hard way while looking for this: **the WebSocket "backlog" is not a boot
log.** `set_backlog_max_size` was 0 on the bench board, and after setting it to 60 the
replay to a fresh client still contained nothing from before that client connected — the
buffer holds frames already sent to clients, not the log. So a reboot wipes what the board
can tell you over the LAN, and the serial console stays the only complete record. That is
why the crash above had to be caught with the console attached.

## The setup access point now waits for the lock, not for the clock — 2026-12-02

The owner's suggestion, and it is the right shape: *keep the AP running until the key is
onboarded, and use 192.168.4.1 as the link*. Closing the access point when the board
joins the home network was closing the door on the pairing that had not happened yet —
because of the routing fact above, the access point's address is **the only address the
phone's browser can talk to** while it is on that access point. So the hold is now:

- `SETUP_AP_HOLD_UNTIL_PAIRED_MS` (5 min) in `main/include/SetupAp.hpp`: how long the
  portal's save path holds the access point. The Wi-Fi callback still uses the short
  `SETUP_AP_GRACE_MS` — a reconnect nobody asked for has no browser waiting on it.
- `dismiss_setup_ap(int holdMs)` waits in one-second ticks, so
  `close_setup_ap_now(reason)` can end the hold within a second of the pairing working.
  The reason goes into the log, because "why did the access point disappear" is always
  asked from the phone and only ever answered here.
- What ends the hold: `/eqiva/status` reporting a registered lock. The pairing page polls
  that endpoint while the person works, so the first poll after registration closes the
  access point. Safe to call from the LAN route table too, since it no-ops when no
  shutdown is scheduled — which is also the reconfiguration case, where the station is
  down by definition.
- When the access point goes down, the web server's route table is re-picked
  (`webServerManager.end(); webServerManager.begin();`). Without that the board sits on
  the LAN still serving the **captive** table, which is exactly what the bench showed:
  `GET /` on `10.9.30.144` answered `302 → /captive-portal`, no `/config`, no `/ws`.
  Re-picking avoids asking anyone to reboot.
- `JoinedBoard.svelte` no longer reboots the board. That reboot was the other half of the
  bug: it took the access point away while the pairing UI under it still needed it. It
  now only watches for the moment the address changes and moves the page to the LAN
  address the portal passed as `?lan=`.

The iOS "open in Safari?" step is **not** affected by holding the access point: that
prompt depends only on the connectivity probe being answered as connected. Holding the AP
is what keeps the portal window alive long enough to see the prompt *and* what makes the
address it hands to Safari loadable. Two things that could still bite, both observable
from the board's log: if iOS roams the phone back to the home network on its own while the
AP is up, the page at `192.168.4.1` goes dead — which is what the `?lan=` follow is for.
And if the hold expires mid-pairing, the log says so (`Station is up: closing the setup
access point in 300 s`).

## Why the handoff could not reach Safari: the portal window rule, and a routing hole — 2026-12-02

The owner's report: the portal page shows a link, tapping it gives a white "waiting to
respond" page, and nothing ever asks *"open in Safari?"* — unlike a hotel portal. Two
separate causes, both ours, both now fixed.

**1. iOS's Captive Network Assistant keeps every link to itself until the network
answers its probe as connected.** The mechanism is documented in the long-standing
answer at [stackoverflow.com/q/23281552](https://stackoverflow.com/q/23281552) and it
is the whole difference between a hotel portal and ours:

> While the request is answered with anything other than Apple's `Success` body, the
> CNA thinks you are not connected… **Every link will open inside the CNA and not in a
> Safari window, no matter what you do.** … When your server finally answers `Success`
> to a wispr request, the CNA will mark as `connected`… At this stage, any link to an
> external url will close the CNA and open in Safari.

That is why `target="_blank"` did nothing, and `target="_system"` would not either
(comment on that thread: *"Neither `_system` nor `_blank` trigger Safari in iOS 9 CNA"*).
The old panel was fighting the container. What the board now does instead:

- the catch-all handler still answers Apple's probe with the 302 to `/captive-portal`
  **until a portal save has succeeded** — that 302 is what makes the portal window
  appear in the first place;
- once the board is on the home network, `handleCaptivePortal()` answers
  `/hotspot-detect.html` (and `/library/test/success.html`) with Apple's own body,
  byte for byte: `<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>`;
- the portal page reloads **itself** after saving, and that request is what makes iOS
  send the probe again — every HTTP request in the CNA window triggers a re-check, plus
  a periodic one about every 40 s;
- the panel's button is now a plain relative link with no `target`, which is the form
  that leaves the window for Safari once the window reads *Done*.

**2. The board does not route between its own two interfaces, so its LAN address is
unreachable from its access point.** `sdkconfig` has `CONFIG_LWIP_IP_FORWARD is not
set`, and lwIP only treats a packet as local when it matches the *receiving* interface's
address. A phone associated with `HK_FA4F9B6A` therefore cannot open
`http://10.9.30.x/…` at all — it can only reach `192.168.4.1`. That is the white page,
exactly: the old panel redirected the phone to the LAN address while the phone was still
on the access point. Consequences now encoded in the UI:

- the success panel's primary action is **relative** (`/eqiva?joined=1&lan=<ip>`), so it
  uses the address the phone can actually reach at that moment;
- `JoinedBoard.svelte` takes the LAN address as `?lan=`, polls both origins
  (`mode: 'no-cors'`, because the board sends no CORS headers and reachability is all it
  needs to know), and when the LAN address answers it moves the page there with
  `location.replace()`. Without that, the reboot it triggers kills the access point, the
  phone roams home, and every poll from the old origin fails — the page would have ended
  at *"not answering"* for no good reason. This is why the component had never been seen
  to work: nobody had run it end to end.
- the panel also prints a **QR of `http://<lan-ip>/eqiva`** (`qrcode-generator` was
  already a dependency for the HomeKit pairing QR). It is the path that survives the
  access point disappearing: the Camera app opens Safari, and by then the phone is home.

**3. The grace period was too short for a human.** `SETUP_AP_GRACE_MS` was 12 s. The
handoff now needs a tap on a button someone has to find and read first, so it is 45 s,
with the reason in the comment next to it.

Not done, deliberately: **no IP forwarding.** Turning the board into a NAT router between
the setup access point and the home LAN would make the LAN address reachable from the
access point, and that is exactly the kind of hole a lock controller should not open for
as long as its open network is up. The handoff is sequenced so it is never needed.
Also not available: a Bonjour name. `hk-fa4f9b6a.local` (and the other candidates) do not
resolve on this network — checked with `dns-sd -G`, `dns-sd -Q` and
`socket.gethostbyname` — while the HomeKit service is advertised (`_hap._tcp` shows the
instance). A stable `.local` address would make this whole dance unnecessary; worth
looking at separately.

**What is still unmeasured:** that the board now answers the probe correctly is a code
fact; that iOS then flips its window to *Done* on this network is the thread's claim, not
a bench observation yet. Two things to watch on the next run, both visible without
looking at the phone: the board logs `Connectivity probe answered as connected…` the first
time it serves the success body, so the capture shows whether iOS re-probed at all. If it
never re-probes, the likely reason is that iOS also checks the same path over HTTPS, where
the board's self-signed certificate fails — and then the QR on the panel is the path that
works, by design.

## Onboarding handoff: the AP stays on, and a scan while it is up — 2026-12-02

Two things the owner hit while testing the portal handoff, and both were ours.

**1. A scan on a running soft-AP breaks the portal on Apple devices.** The diagnostic
build was scanning five seconds after the access point started, to see what the band
looked like:

```
[12297][I][Main] RF scan (at 5 s): 11 networks heard
   1: Skynet-Café  ch=11 rssi=-53   …
```

That is a self-inflicted version of a well-known ESP32 pitfall: `WiFi.scanNetworks()`
takes the single radio away from the soft-AP for the duration of the scan, so clients
lose the network exactly while the portal page is loading or being submitted - the
"Hotspot login could not open the page" family. Removed. The only scan that stays is
the one **before** `WiFi.softAP()` in `pick_setup_ap_channel()`, which is the safe place.

**2. The setup access point stayed up after a successful join, so the phone never came
back to the home network.** Measured, from the board's own WebSocket metrics, while the
owner's phone was still sitting on the board's AP:

```
{"type":"sysinfo","deviceName":"HK-FA4F9B6A","wifi_ssid":"Skynet-Machines",…}
{"type":"metrics","wifi_rssi":-59,…}
```

The board was on Skynet-Machines at -59 dBm and the setup AP was still beaconing, which
is the whole reason a handoff like this feels broken: the phone has no reason to leave a
network that is still there. That is also why every ESP32 provisioning design tears the
AP down on success - Espressif's own provisioning service "will be stopped (and BLE /
SoftAP turned off) automatically" once the credentials work.

The hook was wrong, not the idea: `dismiss_setup_ap()` was only called from HomeSpan's
connection callback (`setConnectionCallback`, which reports connectivity HomeSpan
established itself). A join started by the portal is not something that callback can be
relied on to have noticed. Now the portal save path calls it directly, right after it has
answered the browser (`WebServerManager.cpp`, `captivePortalSaveTask`), with the grace
period and the "did the station connection hold" re-check that live inside
`dismiss_setup_ap()`. The declaration moved to `main/include/SetupAp.hpp` for that reason.

Not touched deliberately: **Misc → Start AP** does *not* auto-close. That button is an
operator asking for the access point; auto-closing it 12 s later would be a trap. The path
is worth knowing, because it is easy to misread: the button hits `/start_config_ap`, which
runs `homeSpan.processSerialCommand("A")` - HomeSpan's own "start access point" command -
and HomeSpan calls the function registered with `setApFunction(apStarted)`, which is
`HomeKitLock::apStarted()` → `conn_cb(0)` → the status-0 branch in `main.cpp`. So the AP
that button raises is ours: `HK_<BT-mac>`, channel picked by scan, 15 dBm, captive routes.

Tooling that came out of this and is worth keeping: **the board's log backlog over
WebSocket**, no serial port and therefore no board reset -

```sh
bun /tmp/eqiva/wslog.mjs ws://10.9.30.144/ws 9000
```

- `/ws` pushes a backlog to a new client (`m_wsBroadcastBuffer`), but `backlog_max_size`
  was **0** on this board, so a fresh connection only sees new lines. Live monitoring over
  the LAN works; historical replay needs that backlog raised first.
- The `sysinfo` frame carries the running build (`version: v0.9-39-g2f2dcdc-dirty`), the
  network the station is on, and the log level; `metrics` carries RSSI, heap and the NFC
  reader type. Useful for checking a board's state without touching it.

## The setup access point went inaudible — 2026-12-02, and it was a transmit-power coupling

Symptom, from the owner: after **Reset Lock** and **Reset Wi-Fi** in the UI, the phone
would not join `HK_FA4F9B6A` ("wrong password"), then would not *list* it at all, on two
iPhones.

What the board said, printed from the driver rather than inferred from a return value
(`log_setup_ap_state`, at start and at +5/+20/+60 s):

```
AP config: ssid='HK_FA4F9B6A' len=11 hidden=0 max=4 beacon=100 dtim=1 auth=3(wpa2_psk) pmf_capable=1 pmf_required=0
AP state:  mode=3 channel=11+0 proto=0x03 clients=0
```

Correct SSID, not hidden, HT20, WPA2-PSK, PMF not required, nothing tearing it down. So
this was never a password problem, and never the AP call sequence either: that block is
byte-identical to `47bc17a`, the build the owner had joined an hour earlier.

Measurements that made the claim checkable rather than anecdotal:

- `networksetup -setairportnetwork en0 <ssid>` distinguishes the two failure modes on
  this Mac: a network that exists answers `Failed to join network X` (it is in the scan
  list), an absent one answers `Could not find network X`. `HK_FA4F9B6A` gave the second,
  while `Skynet-Machines` and `Skynet-Café` - which the board itself measures at -54 dBm
  on channel 11 - gave the first. So the Mac does see 2.4 GHz BSSes and genuinely could
  not hear ours.
- The board's own scan, five seconds after boot, with `pick_setup_ap_channel()` added:

```
Setup AP channel: channel 11 penalty 389 | channel 6 penalty 88 | choosing channel 6
```

  Channel 11 is the congested one (four Skynet BSSes at -53 dBm). Congested, but not the
  whole story: moving to a quiet channel did **not** make the access point appear.

The actual coupling: `HomeKitLock.cpp:209` installs the TinyS3 transmit-power workaround
inside `homeSpan.setWifiBegin(...)`, which HomeSpan runs **only when it begins the station
with stored credentials**. **Reset Wi-Fi** erases those credentials, so the hook never
runs, and the chip operates at full TX power. That is precisely the vendor's documented
failure mode - *help.unexpectedmaker.com/docs/boards/wifi-stability-issues*: original P4/P7
ESP32-S3 boards are unstable "especially when using full TX power and when native USB is
enabled", affected cases listed explicitly include **operating an access point**. The
access-point path had no cap of its own. So the owner's own reset is what changed, and it
took the lock credential with it.

Fix, in the access-point path (`main.cpp`):

- `apply_wifi_tx_power_limit()` after `WiFi.softAP()` and the protocol set, same
  `CONFIG_EQIVA_WIFI_TX_POWER_15_DBM` switch as the station path.
- `pick_setup_ap_channel()`: listen before transmitting, take the quieter of 11 and 6 by
  summing the RSSI of every BSS whose centre is within four channels of the candidate.
  Never below 6, because on this board family low channels are a hardware problem of their
  own, and never pinned to a channel that a neighbour happens to own.

Verified on the bench, same board, same bench, same time of day:

```
[10091][I][Main] Wi-Fi transmit power limit applied: 60 quarter-dBm
[10105][I][Main] AP state (at start): mode=3 channel=6+0 proto=0x03 clients=0 tx=60 quarter-dBm
[24467][I][wifi] station: d4:ce:40:e3:0c:e2 join, AID=1, bg, 20
[25688][I][esp_netif_lwip] DHCP server assigned IP to a client, IP is: 192.168.4.2
```

Two rules worth keeping. **A driver-side dump of the access point's own parameters is the
only honest way to argue that it is up**; `WiFi.softAP()` returning true, the netif coming
up and the DHCP server starting all said "up" for an access point nobody could hear. And
**a workaround that lives in one Wi-Fi path silently stops applying when the other path is
not taken** - credential state changed the radio's operating conditions without a line of
firmware changing.

Side effect of this session's diagnosis, kept because it is useful: the boot now logs the
AP state three times after start (`at start`, +5 s, +20 s, +60 s) and the neighbours the
band can hear. Also still open as a wart: the `webui` custom target in
`main/CMakeLists.txt:26`, which every `idf.py build` depends on, hung for nine minutes at
0 % CPU on `bun install && bun run build` - the same commands take 47 ms and 485 ms by
hand. `CI=1` skips that target (`if(NOT DEFINED ENV{CI})`) while still regenerating the
littlefs image from `data/dist`, which is how the app-only rebuilds in this session were
done. Not diagnosed.

## The portal hands the phone over — 2026-12-02, and the access point closes behind it

The owner pointed out that every hotel portal redirects to a page once the network
join succeeds, and asked for that instead of instructions on screen. Correct, and
the code already had the opening:

```c
bool connected = connectWiFi(ssid, password, 15000);   // joins the home network
std::string ipAddr = WiFi.localIP().toString();        // has the LAN address
httpd_resp_send(req, response...);                     // still serving, AP still up
```

The board associates **before** it answers the form, and the setup access point is
still up, so for a few seconds it is reachable on both networks and the browser can
be handed across. Hotels can always do this because their portal never changes
network; here the board is the thing that moves, which is why the first attempt at
this design (print the address, tell the owner to open Safari) was the weak
version.

Three changes:

- **Portal:** on success, `window.location.assign('http://<ip>/eqiva?joined=1')`.
  The old behaviour - a background `rebootDevice()` one second later - is what made
  the handoff impossible: it dropped the access point under the navigation.
- **`JoinedBoard.svelte`** at the landing page does the reboot instead, then polls
  `/eqiva/status` until the board answers and clears itself, leaving the pairing
  card. The `?joined=1` marker is stripped immediately with
  `history.replaceState`, so reloading that page cannot reboot the board again. It
  has to reboot: the web server chose its route table for access-point mode at
  start-up and only picks the full one at boot.
- **`dismiss_setup_ap()`** in `main.cpp`, called from HomeSpan's Wi-Fi callback on
  status 1: stop the captive DNS server, `WiFi.softAPdisconnect(true)`,
  `WiFi.mode(WIFI_STA)`. Not instantly - a **12 s grace period**, because the
  browser that just submitted the form is still associated with that access point
  and is being handed the other address; cutting it mid-navigation produces a failed
  load. And the shutdown is re-checked when the grace expires: if the station
  dropped, the AP stays, because it is the only way back into the board.
  `start_captive_portal()` re-arms the flag, so the next association closes it
  again.

**Why there is no "keep the AP on" setting yet.** `WebServerManager::begin()` picks
the route table from `isApMode`, which is true for `WIFI_MODE_APSTA`: while the
access point is up, the board serves the **captive** table - no HTTPS, none of the
normal endpoints - even to clients on the home network. So a flag that kept the AP
up would degrade the board's own web UI, which is worse than the problem it solves.
The ordering if anyone wants it: make the route table depend on *station up* rather
than *AP present*, then add `keepSetupAp`. Note that `misc_config_t` is stored as a
**binary blob with no version field**, so appending a field risks resetting stored
settings; Wi-Fi credentials are HomeSpan's own NVS keys and survive.

**Build failure, recorded because the guard earned its keep.** The first
flash attempt failed: the grace-period constant and its `std::atomic` flag ended up
defined twice after a move edit.

```
main.cpp:98:22: error: redefinition of 'constexpr const int SETUP_AP_GRACE_MS'
main.cpp:99:26: error: redefinition of 'std::atomic<bool> apShutdownScheduled'
build failed, nothing flashed
```

Verified cold after the fix, both sides, without touching the board: the app image
contains `Setup access point is off`, `Station is up: closing the setup access
point` and `Captive-portal DNS server stopped`; the filesystem image, extracted and
gunzipped, contains `joined=1` in the bundle. What is **not** verified is any of it
running: the boot after flashing went straight to station, so there was no access
point to close and the new path never executed. That needs a real portal session -
BENCH check 17.

Side note from the same boot log: the owner had set the reader to none, and it
behaves - `NFC reader type: none (3)`, `NFC disabled: no reader, no reader pins, no
polling task. HomeKit control only.`, and no PN532 errors. BENCH check 13 closed on
the firmware side.

## Unlock never worked, lock worked sometimes — 2026-12-03, both causes found in the code

Reported by the owner after the HomeKit wiring landed: locking "seems to work, only
sometimes", unlocking "never seems to work". No new measurement was needed to find
this one - the archived session rows from 2026-12-02 already contain the shape of
it, and reading the actuation path end to end named both causes. What follows is
what the code provably did; what the lock does back is still unmeasured.

**Cause one, and it is the one that fits the two symptoms exactly.**
`Runner::Impl::driveAction` sent the `COMMAND` and then ended the session at the
first `STATUS_INFO` naming any resting position, calling that the verdict:

```cpp
if (!isTerminal(event.status.status)) continue;
const bool satisfied = (action == Action::Lock && status == Locked) ||
                       (action == Action::Unlock && (status == Unlocked || status == Opened));
if (satisfied) return Stage::None;
result.error = ErrorCode::SessionRejected;   // "lock ended in locked after unlock"
```

A `COMMAND` only starts the motor. The lock answers the first status question about
15 ms later with where the bolt already was, and may not begin moving for 5-15 s. So
an unlock was answered with its own starting position, declared a refusal, and ended:
`close/ok` never appeared for an unlock, and the archived `action=1452 ms` is the
tell - 1.4 s is not a bolt travel time, it is a session that gave up before the
motor started. A lock passed only when the first answer happened to be `Moving`.
That is "unlock never works, lock only sometimes", with no hardware involved.

**Cause two, and it was hiding behind the first.** The reconcile step read the bolt
in a session of its own and skipped the command if that read looked like the target.
`toLockState()` mapped eqiva `Opened`(4) onto `UNLOCKED`, so a lock answering
`Opened` made an unlock request look already satisfied and **no command was ever
sent**. Reading first was right; accepting `Opened` as proof of an unlocked bolt was
not, and that substitution is why the second cause was invisible: the request was
never issued, so it could not fail in a way the log described.

That same pair of sessions is also the reason a good read was followed by
`scan/peer-not-found`: the second session began by scanning for a lock that had
stopped advertising because we had just been connected to it, which BENCH had
recorded as needing ~10 s of spacing and the code never provided.

What it does now, in one session: read where the bolt is inside the connection it
already holds, send `COMMAND` only when that read says the bolt is not where it is
being asked to go, then watch for the position the command was meant to produce,
asking every 1.5 s for as long as `actionMs` allows. The decision is a header-only
unit, `components/eqiva/include/eqiva/motion.hpp`, because it is the part worth
arguing with and the part a door cannot check twice in a minute:

- `alreadyAtTarget()` — skip the command only on the position's own word. `Opened`
  never satisfies UNLOCK here.
- `reachedTarget()` — once a command has been sent, `Opened` does count for UNLOCK.
  The asymmetry is deliberate and documented in the header: **refusing to move the
  bolt needs certainty; deciding a command worked settles for the best evidence
  available.** An unnecessary motion is a nuisance; an unlock silently skipped
  because the lock said something ambiguous is a door that does not open.
- `observe()` — a post-command report of the pre-command position, inside a 20 s
  start window, is not a verdict; it is what the lock says before it has begun.
  `Moving` and `Unknown` are never verdicts. Past the window, "never moved" and
  "moved and ended elsewhere" are separated, because they are different faults.

`Result` now carries `commandSent` and `motionSeen`, and they are in the one-line
session record, `/eqiva/status` (`lastJob.commandSent`, `lastJob.motionSeen`) and the
bench summary (`cmd=`, `motion=`). `ErrorCode::ActuationFailed` distinguishes "the
lock was reached, the command was written, the bolt did not do the job" from a link
failure, which used to be reported as the same `SessionRejected`.

**Status sync into HomeKit had its own two defects**, both found by reading the HAP
spec rather than HomeSpan's naming. (`LockTargetState` 0 = unsecured = unlock,
1 = secured = lock; `LockCurrentState` 0 unsecured, 1 secured, 2 jammed, 3 unknown.
HomeSpan's own docs describe the target characteristic as `UNLOCK(0)/LOCK(1)`, which
is correct but has twice invited an inversion here; the bus vocabulary is **not**
inverted, and the hypothesis that it was is discarded.)

- The old `toLockState()` turned a `Moving` report into `UNLOCKING`(4) or
  `LOCKING`(5) and those went into `LockCurrentState`, whose HAP range is 0-3.
  HomeSpan logs `*** WARNING: Attempt to update Characteristic::... with setVal(4)
  is out of range [0,3]. This may cause device to become non-responsive!` and
  transmits it anyway. Nothing publishes those values now: a `Moving` report
  publishes nothing at all and surfaces as `inMotion`, and the last position the lock
  really reported stays on screen. HAP has no "in progress" lock value on purpose -
  an in-flight request *is* `target != current`.
- Nothing ever reset `LockTargetState` when a command failed, and HomeSpan commits it
  the moment `update()` returns true. So a request the hardware could not satisfy
  left the Home app showing "unlocking" for as long as the board was powered. The
  controller now owns that request (target, timestamp) and closes it: `applyResult`
  decides whether the request is still live, and a request that ends off-target
  publishes the new `LOCK_SYNC_STATE`, which sets both states in `LockManager`
  **without** publishing `HW_ACTION` - so the correction can never arrive back at the
  worker as a command. A poll that happens to run while a request is live may move
  the current state but may not retire the request: it is not the session that asked.
  The same gap had a quieter, more common form at boot. The service constructor seeds
  `LockTargetState` from `LockManager`, whose target starts at `LOCKED`, and the boot
  read - a read, because auto-actuation is off - published only the current state. So
  a board that booted with the bolt unlocked reported current=unlocked with
  target=locked, which is exactly HAP's sign of a request in flight: the Home app
  showing the lock as pending with nobody having asked for anything. The first read
  now sets both, and `target != current` means what it is supposed to mean: something
  is outstanding.

A related queue rule changed in the same pass, because it produces the same stuck
state: a queued actuation older than 15 s used to be dropped as stale. A session runs
5-8 s when the lock is advertising and up to a minute when the bolt has to be watched,
so a second tap during the first is ordinary, and dropping the **newer** ask left the
Home app showing the state that tap asked for while the board never intended to reach
it. A reconcile job is now dropped only when a newer reconcile superseded it
(`Job::seq` against `m_reconcileSeq`), which is what the person meant, and its
deadline moves to the request lifetime (120 s) instead of 15 s.

The invariant that makes the bus-to-characteristic direction safe, checked against
HomeSpan rather than assumed: `setVal()` never sets `updateFlag`
(`HomeSpan.cpp:2555` sets it only in `loadUpdate()`, which only the HAP request path
calls). A server-side write therefore cannot re-enter the service's `update()` and
cannot loop back into `HW_ACTION`. Note what is still inherited and untouched: every
AppEventLoop callback runs on the default event loop task, so characteristics are
written from a task other than HomeSpan's poll task, and there is no `homeSpanPAUSE`
anywhere in `main/`.

Two smaller findings from the same read-through, both fixed: `act-eq3.sh` compared
the finished stage against `done` while `eqiva::stageName(Stage::None)` returns
`none`, so its "wrong end position" branch was dead and that case surfaced only as a
bare TIMEOUT; and the bolt-test card decoded `verifiedState` with the eqiva wire
table, so **a real unlock displayed "unknown" and a real lock displayed "moving"** -
the page was reporting a working lock as broken. `verifiedState`/`requestedTarget`
(lock vocabulary) and `lastJob.lockStatus` (wire vocabulary) are now named apart in
the JSON, the TS types and the card, and the card waits for a session to have run
rather than for the first resting position it sees, which is the position from before
the command.

Verified, and only this: host suite **246 checks, 0 failures** (41 of them the new
motion policy); firmware compiles for the bench target (`build-tinys3`, `app`
target, no new warnings from these files); `bash -n` on both bench scripts. Not
verified: every word of it at a door. The specific unknowns, in the order the bench
will meet them - does an unlock now move the bolt; how many seconds really pass
between `COMMAND` and the first `Moving` report (the 20 s window is an inference from
BENCH's 5-15 s, not a measurement); whether the bolt ever reaches its target with no
`Moving` report in between; and whether a Home app that watched a failed unlock stops
showing "unlocking" within the two-minute request window. BENCH checks 4, 6 and 14
are all still open, and check 32 is the new one.

## Updating by air — 2026-12-04, the machinery was already there, the identity was not

Goal: keep the board at the door and change its firmware over the network, so that
"fix a bug" does not mean walking to the door with a cable. What this session
established is that the hard half was already in the tree and inherited from
ESP-IDF, and the missing half was being able to **prove afterwards which build the
board is running**. No over-the-air update has been performed on these boards: every
update recorded in this file is a cable flash, and the first OTA is still ahead.

**Already implemented, and now measured against a live board.** The bench target's
partition table (`with_ota_8mb.csv`, chosen per target by `sdkconfig.tinys3:597`) has
two 3 MB app slots with an `otadata` record; the app is 1,975,968 bytes, so 37 % of a
slot is spare. The web image is padded to 1,835,008 bytes; see the Dec 5 packaging result above. `POST /ota/firmware` and `POST /ota/littlefs` are one handler
(`WebServerManager.cpp:543`, `:2563`): async, 4 KB chunks, `esp_ota_begin`/`write`/
`end` then `esp_ota_set_boot_partition`, reboot unless `?skipReboot=true`, progress
broadcast over the WebSocket. Asking the board over `/ws` (new helper
`scripts/eq3_ws.mjs`) answered, live:

```
{"type":"sysinfo","version":"eqiva-onboarding-iphone-2026-12", "deviceName":"HK-EQ3-Curte", ...}
{"type":"ota_info","running_partition":"app0","next_update_partition":"app1"}
```

So the A/B machinery is not theoretical on this board: it is on `app0` with `app1`
reserved. The web UI is updatable the same way - the same endpoint with the littlefs
image - which matters because the app and the web assets have to travel together (the
trap `flash-eq3.sh` exists for).

**What the board can tell you about its own build, exactly.** ESP-IDF puts an
`esp_app_desc_t` inside the app image. Reading it out of `build-tinys3/HomeKey-ESP32.bin`
(`eq3_app_desc` in the new `scripts/_eq3_idf.sh`) gives, at +16/+48/+80/+112/+144
from the `0xabcd5432` magic: version `eqiva-onboarding-iphone-2026-12`, app name
`HomeKey-ESP32`, build time `16:53:18`, IDF `v5.5.5`, and the ELF digest. That mapping
was **confirmed against the running board**, not taken from a header: the string at +16
is byte-identical to what `sysinfo.version` reports.

Two consequences of how that version is filled in, both found by comparison rather
than by reading, and both worth knowing before a push:

- The version is the **nearest git tag**, not the commit. An image built six commits
  past the tag carries the tag alone, so commits do not move the string the board can
  report - only tags do.
- The field is 32 bytes and the value is **truncated**. The tag
  `eqiva-onboarding-iphone-2026-12-03` arrives as `eqiva-onboarding-iphone-2026-12`,
  and so would `-2026-12-04`. Two tags sharing a 31-character prefix are
  indistinguishable over the air.

Hence `ota-eq3.sh` refuses to push an image whose version equals what the board
already reports: after such a push the only evidence that anything changed is the slot
flipping, and a second push flips it back. Tag the build you are pushing.

**The version string lags the commit it was cut from.** `CMakeLists.txt:12` runs
`git describe --tags` at **configure** time, so a new commit - or a new tag - does not
reach `esp_app_desc_t` until CMake re-runs. Hit live on 2026-12-04: the artifact was
genuinely rebuilt (its `idf-sha` moved, the binary grew by 896 bytes) and still carried
the previous build's tag, so the version gate refused the push. `touch CMakeLists.txt`
before building is what makes the identity move with the commit. The refusal itself was
right - it was refusing to push an image whose air-visible name belongs to a different
image - but nothing in the message says the artifact, not the board, is the stale half.

**Rollback is configured and currently armed but never fires.**
`CONFIG_APP_ROLLBACK_ENABLE=y` and `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`
(`sdkconfig.tinys3:424,3247`). ESP-IDF's model is that the new image boots in
`PENDING_VERIFY` and the application confirms it once it has proved itself. Here the
decision is taken by arduino-esp32's weak default, which always confirms:

```c
bool verifyOta() { return true; }   // esp32-hal-misc.c:262, called at :321
```

So a **corrupt or unbootable** image falls back to the other slot, and an image that
boots but is functionally broken - BLE down, lock unreachable, web server wedged -
becomes permanent. Closing that is a small change (override the weak hook, or defer
with `verifyRollbackLater()` and confirm once the web server has answered and a lock
status read has succeeded), and it is deliberately not done yet: the OTA path should be
walked once with the existing behaviour before a self-test starts deciding at the door
whether a build stays. Note what two slots already guarantee: as long as the board
answers HTTP, going back is just pushing the previous `.bin`, which the laptop has.

**Two defaults that deserve a decision, recorded rather than changed.** `WEB_AUTH_ENABLED`
is `false` (`defaults.h:133`) and `webHttpsEnabled` is `false` (`config.hpp:199`), and
`basicAuth()` returns true immediately when auth is off - so with the shipped defaults
`POST /ota/firmware` is an **unauthenticated firmware-rewrite endpoint on the LAN**,
over plain HTTP, on a door lock. Related: every `eq3-*` script talks plain HTTP, so if
HTTPS is switched on the board stops being discoverable by that tooling. Left as the
owner's call, per this session's decision.

**Tooling added.** `scripts/ota-eq3.sh` builds, cold-verifies the artifacts through
`flash-eq3.sh --verify` (the same checks the cable path runs, so a stale littlefs
image is refused - caught live, on the first run of the new script), reads the version
and slot from the board, refuses an image bigger than its partition (`eq3_partition_size`
in `scripts/_eq3.sh`, reading the table the build resolved out of
`build-<target>/config/sdkconfig.json`; this is what turns the exactly-full web
partition into a message before the push rather than a 200 from the board after one),
refuses a version that has not moved, pushes **web then app** with `skipReboot` so an
interrupted pair can never leave a new app booting over an erased web partition,
reboots, re-resolves the address across the reboot, then confirms: the reported version,
the slot that is now running, and the asset names the board serves compared against what
the build produced. `scripts/eq3_ws.mjs` is the WebSocket client that makes the first
two readable from a shell. `scripts/_eq3_idf.sh` now holds the toolchain activation and
the full `idf.py build` for both entry points - that block had to exist once, not twice,
because it is the fiddliest part of the toolchain dance (`flash-eq3.sh` was refactored
to use it, no behaviour change). Everything above that needs a wire was exercised
against the live board with `--dry --no-build`; the push itself has not been.

One weakness in the cold verification is worth recording, because it is the kind that
produces a plausible-looking pass. Those checks are mtime-based: `spiffs.bin` newer than
`data/src` proves the image was made after the sources changed, not that it contains
them. So the current artifacts were confirmed the stronger way - a 128-byte probe from
the middle of every gzipped asset in `data/dist` (including `index.html.gz`) was found
verbatim inside `spiffs.bin`, which shows the image carries exactly this bundle. That
probe has not been added to the scripts, and the byte-for-byte comparison is only valid
because littlefs stores the assets already gzipped and uncompressed.

Still unproven after the first real push (the push happened, 2026-12-04, see BENCH 33):
whether the rollback path does anything useful beyond the corrupt-image case; whether
the board keeps its address across the reboot - it answered `10.9.30.144` again, so the
re-discovery in the script was not needed this time, which is not the same as it being
unnecessary. Measured in the end, and both of them cost a failed push to learn: a
1,835,008-byte web image pushes in 4.7 s with BLE running (`4.7 s`, no coex trouble),
and an interrupted littlefs push leaves a **404 web UI over a working JSON API**.
Two client-side traps, both mine, both now fixed in the script: curl's
`Expect: 100-continue` (this board never answers `100`, so the request dies as a
header timeout at 5 s - `-H 'Expect:'`), and the server's four-socket pool with
`lru_purge_enable` reaping an upload mid-body at a fixed 5,592 bytes when other
clients are attached.

## Configuration as resolved for the bench target

`sdkconfig.defaults` plus `sdkconfig.defaults.esp32s3` (both tracked) resolve to:

```
CONFIG_IDF_TARGET="esp32s3"
CONFIG_ESPTOOLPY_FLASHSIZE="16MB"
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="with_ota_16mb.csv"
# CONFIG_SPIRAM is not set (verified diagnostic build)
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y, central only, MAX_CONNECTIONS=1
CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y
CONFIG_FREERTOS_HZ=1000
```

`CONFIG_ESP_COEX_SW_COEXIST_ENABLE` is asserted explicitly in
`sdkconfig.defaults` and confirmed in the resolved `sdkconfig` with Bluetooth
enabled, as the architecture brief requires.

The 8 MB TinyS3 build needs the `sdkconfig.defaults.tinys3` profile so it uses
`with_ota_8mb.csv`, with 3 MiB app slots. See the explicit build command in
`README.md`. The earlier TinyS3 measurement of `0x1e7170` (1,995,120 B) used
unmodified upstream HomeSpan. The classic ESP32 comparison below isolates the
effect of the HomeSpan changes with the same configuration in both builds.

## Recovering from a lost uplink on its own — 2026-12-09, ported from HomeKey-ESP

Check 30 recorded that `conn_cb(0)` had exactly one caller, so a lock whose station
dropped never raised its own access point: a board in a sealed enclosure went
unreachable until someone pulled power. The feature was ported from
[`HomeKey-ESP`'s guide](https://github.com/dlbogdan/HomeKey-ESP/blob/9c4d87ff9ccace10d618a4934a6c830fd34493e0/patch-recover-from-wifi-loss.md)
(`b5711da` and `1bf83a5`), with adaptations for the EQIVA setup flow.

**Where the decisions live.** `main/include/WifiLossRecovery.hpp`, header-only and
free of IDF types, exactly like `SetupFinish.hpp`: `decide()` (should the portal be
raised) and `decideExit()` (may a raised portal reboot the board). Both are checked
by `testWifiLossRecovery` in `test/host/src/tests.cpp` — 28 checks, suite now **383
checks / 0 failures** (355 before). This is the second time a portal decision has
been pulled out to the host because it could not otherwise be trusted: what a change
here costs is a person standing at a door with no way in.

`main.cpp` keeps only the state those decisions read (`s_staUp`, `s_staDownSince`,
`s_portalUp`, `s_recoveryPortal`, `s_portalUpSince`), the two ticks in `loop()`, and
the actions they ask for. The tick split *is* the state machine: while `pollHS` is
true the board is a station and the question is downtime; once `start_setup_ap()`
has stopped the polling, the only portal question left is the idle reboot. Neither
tick blocks, neither parks the loop.

**Four places the guide was not followed, each with a paid-for reason.**

1. The portal is brought up by this fork's `start_setup_ap()`, not the guide's body.
   The guide pins channel 11, uses `WIFI_MODE_AP_STA` and no TX cap; BENCH 18
   measured that configuration as inaudible to iPhones. Channel picked by
   listening, 15 dBm, HT20: kept.
2. `status != 0`, not the guide's `status == 1`. HomeSpan reports
   `(connected + 1) / 2`, so `== 1` ignores every reconnect after the first — the
   bug already fixed at `main.cpp:402-406`.
3. **The idle reboot applies only to a portal the watchdog raised.** The guide times
   out *the* portal. This fork deleted four clocks on 2026-12-03 (12 s, 45 s, 300 s,
   and an activity extension) because each closed a live setup network under someone
   still working. An onboarding AP, a credential-free boot, and **Misc → Start AP**
   still end only on `POST /setup/finish`. `raisedByWatchdog` is the first check in
   `decideExit()` and the first check in the suite.
4. The guide's `WebServerManager::end()` teardown fixes and its `dns_server.c` reply
   hardening were already in this tree and were not re-applied.

**What §4 of the guide asked for and this tree did not have.** The access point's
lease now names itself as the resolver: `esp_netif_dhcps_option(DOMAIN_NAME_SERVER)`
alone hands out an *empty* list, because the address comes from the interface's DNS
info, so it is `esp_netif_set_dns_info(ESP_NETIF_DNS_MAIN, ap-ip)` as well, with the
set done around a `dhcps_stop()`/`dhcps_start()` (a set on a running server answers
`ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED`) and every result printed.
`start_captive_portal()` now refuses to start a second responder — the handle is
never freed in this tree, because stopping it wedged a board silent on 2026-12-06.
`dns_server.c` retries a failed `bind()` five times instead of falling through to
`recvfrom()` on a socket that owns no port, which upstream turns into "no redirect
for the rest of the boot" while the log still claims the server started.

**New inputs the exit decision needs.** `LockManager::isActuating()` (the momentary
output's revert is armed), and `WebServerManager::requestIdleMs()` plus
`saveInProgress()`. The idle stamp lives in `getInstance()`, which every handler that
touches the manager reaches — deliberately *not* in `handleCaptivePortal()`, because
that is where Apple's connectivity probe lands, and iOS sends it roughly every 40 s
for as long as its captive window is open: counting it would hold an abandoned portal
open forever. `handleWifiScan()` was the one portal endpoint that read no member and
therefore went unrecorded; it now stamps through `getInstance()`. The save guard is
taken in the handler before `xTaskCreate`, not inside the task, and released after
the reply is out; both tasks have a single exit path, checked.

**Bench status.** The classic ESP32 build with the HomeSpan changes was flashed and
booted after an NVS erase. The console confirmed the setup AP and DHCP DNS offer
(`192.168.4.1`); the build used 1,860,432 B of the 1,900,544 B app slot. The
credential-free setup AP does not exercise watchdog entry or idle reboot; those
remain checks 42 and 43 in `BENCH.md`.

The HomeSpan changes are pinned at `684adc5` in `dlbogdan/HomeSpan`. The same
classic configuration built a 2,020,576 B app with unmodified upstream HomeSpan,
120,032 B over the slot. Neither build comparison required disabling a firmware
feature. On a fresh clone, ESP-IDF v5.5.5 generated the same classic ESP32
configuration values from the tracked defaults as in the flashed bench build.

## The log stream came back, as a build option — 2026-12-09

`/ws` was hard-off (`kServeWsRoute = false`). It is now
`CONFIG_EQIVA_SERVE_WS_ROUTE` in `main/Kconfig.projbuild`, **default n**, taken by
`sdkconfig.defaults.esp32` and left off for the `esp32s3` layers: the door
board is the one that runs BLE central, and that is where the heap cost was
measured (check 40, 16,072 B → 6,784 B internal for one attached log client).
On the classic bench board the same client cost **3.1 KB at the internal
low-water mark** (80,856 B → 77,708 B), `ws_frames_dropped` stayed 0, and
`ws_send_task` fell to 1,096 B of its 4,096 B stack free. Numbers, the frames
observed and the stack marks are in `BENCH.md`, "`/ws` is a build option now".

The option costs no flash: the registration code is compiled either way, and
enabling it deletes the two skip branches, so the classic app went
1,860,432 B → 1,860,368 B (−64 B) in the 1,900,544 B slot, 40,176 B free.

**A layer that did not apply, caught before writing.** Adding a Kconfig symbol
and its `sdkconfig.defaults.esp32` line then building through `eq3_build`
produced a green build with the symbol absent: `idf.py build` re-runs the
kconfig step only if something forces a re-configure, and no cache variable had
changed — `sdkconfig.pico32` and `build-pico32/config/sdkconfig.h` were still
the Dec 6 files. This is the same failure shape the scripts exist for (the stale
`spiffs.bin`), so `eq3_build` now compares every `Kconfig*` and
`sdkconfig.defaults*` against `build-*/config/sdkconfig.h` and runs
`reconfigure` first when any is newer. Verified after that:
`sdkconfig.pico32:443 CONFIG_EQIVA_SERVE_WS_ROUTE=y`.

**Flashed to the classic bench board** (`ESP32-D0WDQ6` `c8:c9:a3:d1:c3:04`,
`/dev/cu.wchusbserial203440`, `build-pico32` + `sdkconfig.pico32`,
`flash-eq3.sh`, so app and littlefs only — the board already carried
`with_ota_4mb.csv`): app 1,860,368 B `@0x20000` and `spiffs.bin` 262,144 B
`@0x3c0000`, both hash-verified on read-back; ELF `67e6c37e5`, compiled
16:01:15. Boot: `HTTP server started, free heap: 77,052`, routes registered,
no `Failed to register URI`. The board then associated with `Skynet-bench`
(owner entered the credentials through the portal after the earlier NVS erase)
and answered at `10.9.30.65`: `GET /eqiva/status` fine, and over `/ws`
`sysinfo`/`metrics`/`logs` frames plus `ota_info` running `app0`, next `app1`.

## The first over-the-air update on the classic board, and what it broke for the cable

`./scripts/ota-eq3.sh --target pico32 --host 10.9.30.65` pushed the same
1,860,528 B app (the portal-watchdog fix included) over the network for the
first time on this board family. The board answered
`{"success":true,"message":"Update Complete"}`, rebooted, came back at
**the same address `10.9.30.65`**, and `ota_info` moved from running `app0` to
**running `app1`**: the inactive slot was written, `esp_ota_end()` accepted it,
the boot target moved. The per-file web push correctly found the partition
current — digest `d8f90c018caaa97f…` over 6 files (166,847 B), nothing sent —
and confirmed the board is serving this build's bundle.

Two facts about that run are worth keeping, because both make the network path
harder to trust than it looks:

- **The version did not move.** The air-visible string comes from
  `git describe` truncated to 31 characters:
  `eqiva-bolt-decide-2026-12-05-12-g0c9cd29` → `eqiva-bolt-decide-2026-12-05-12`.
  An uncommitted tree reports exactly the string the tagged build reported, so
  the script's own "version has not moved" refusal had to be waived with
  `--allow-same-version` and the version is not evidence in this run. The slot
  flip is.
- **The build stamp is the configure step's, not the binary's.** That image's
  mtime was 16:42 while its app descriptor still said `built=16:01:15`, because
  `__DATE__`/`__TIME__` come from the generated version header, which an
  incremental build does not touch. So `--allow-same-version` plus a stale
  `built=` leaves no artifact fingerprint in the served metadata at all. The
  fingerprint that does exist is the ELF hash: `esp_app_get_description()->elf_sha256`,
  `f5152276fdcab6c9…` for this build. The board's next boot banner printed
  `app_init: ELF file SHA256: f5152276f...`, which is what closes the loop on
  what is actually running. A cold verify (`eq3_app_desc`) prints it next to the
  version and the stamp.

**The cable trap this opened.** `build-pico32/flash_args` lists
`0x19000 ota_data_initial.bin`, and `flash-eq3.sh` deliberately writes only
`HomeKey-ESP32.bin` and `spiffs.bin` — which is right for an untouched device
that boots app0, but not after an OTA has moved the boot target to app1. A
cable run then writes the new image into app0, leaves otadata selecting app1,
hash-verifies every write, and reports success while the board goes on running
the image that run replaced. `flash-eq3.sh` now writes
`ota_data_initial.bin` too whenever it writes the app, so a cable flash always
pins the slot it just wrote.

## The portal watchdog asked 37 times, and one log line lied — 2026-12-09

The first measured outage run (transcript and table in `BENCH.md`, "The outage
ran by itself, end to end") exposed two things, both fixed here:

- **37 identical reboot decisions.** `portal_watchdog_tick` runs at 20 Hz and
  `wifi_loss::decideExit()` is stateless, so all 37 ticks inside the
  `AP_TEARDOWN_FLUSH_MS` (2,000 ms) window answered `Reboot`: 37 WARN lines, 37
  open/set/commit cycles of the reboot marker's NVS key, 37 credential reads and
  controller snapshots. `end_setup_ap()`'s `apTeardownRunning` guard cannot cover
  it because that guard answers before its own log, so it covers only that
  function's work. Now a one-shot `s_portalRebootAsked`, cleared when a pass
  stops pointing at a reboot and when the teardown fails to schedule — which is
  why `end_setup_ap()` now returns whether a teardown is in flight, and
  `main/include/SetupAp.hpp` says so. The decision functions are untouched, so
  `testWifiLossRecovery`'s 383 checks still cover them; the latch is `main.cpp`
  and is proven by the second run printing **one** line.
- **`Restarting; the board will be at 0.0.0.0`.** That line prints
  `WiFi.localIP()`, which is `0.0.0.0` in exactly the case the watchdog exists
  for — a board with no station address — so it promised an address that never
  resolves at the one moment a person needs one. It now names `WiFi.softAPIP()`
  when there is no station address.

Also measured in the same transcript and worth recording: `/ws` survived the
outage — the client socket died with the route
(`httpd_ws_send_frame_async: Failed to send WS header`) and the server logged
`Removed WebSocket client fd=53, remaining: 0`, with the status timer stopping
along with it.

**Log level, not a lossy reader.** An earlier note blamed the missing INFO lines
on the capture. It was the board: `GlobalLogLevel` was absent from NVS at one
boot (default `INFO`) and present at the next, and the transcript shows
`Log level '3' successfully commited to NVS.` at uptime 234,831 — a UI save. With
the level back at 3, the INFO lines (`Ending the setup access point:`,
`Restarting; …`, `task ap_off ends with …`, the `[wifi]` state chatter) all
appear. The passive reader `listen_classic.py` (raw `os.open`, never touching
DTR/RTS) loses nothing; pyserial and `idf.py monitor` do reset this board.

**The IDLE tasks trip this tree's own stack floor.** With a `/ws` client
attached, the classic board printed `task IDLE0/IDLE1 has 912 B of stack left,
under the 1024 B floor` 35 times in one 165 s window — the report rides the
5 s status timer, which runs only while a client is attached. IDF's default idle
stack is 1,536 B and this tree warns under 1,024 B, so the warning is correct
about a real margin, and it is noise only because nothing deep ever runs there.
`CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=2048` is now in `sdkconfig.defaults`
(2 × 512 B of internal heap) rather than filtering IDLE out of the report.
Cost on the classic target: 1,860,528 B → 1,860,720 B (+192 B), 39,824 B free in
the 1,900,544 B slot. **Not yet flashed or re-measured** — the margin claim
(idle stack high-water with 2,048 B) needs a bench read.

Note for whoever configures next: `sdkconfig.pico32` carried a literal
`CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=1536` from an earlier session, and
generated `sdkconfig` files override the layer files — the new default did not
apply until that line was deleted and `reconfigure` re-run.

## The TinyS3 layer was not reaching the TinyS3 build — 2026-12-09

That note above is the visible tip of something bigger, found while preparing the
first over-the-air update of the door board. `scripts/check-sdkconfig-layers.sh`
(now in the repo) compares every generated `sdkconfig.<target>` against the layer
files its own build directory claims to read. ESP-IDF loads the layer files first
and the generated file on top, so **a value already written there wins**: a layer
change reaches only a symbol that is new to that file. Against the board in daily
use, 15 of the layer's symbols were not in effect, and nine of them were the
memory work this tree documents as done:

| now in effect on the door board | what the docs say it buys |
|---|---|
| `CONFIG_ESP_WIFI_IRAM_OPT=n`, `…RX_IRAM_OPT=n` (+ the legacy `ESP32_WIFI_*` aliases) | the non-IRAM Wi-Fi library variant; measured at −30 KB of static D/IRAM, main heap `0x37048 → 0x3E590` |
| `CONFIG_ESP_PANIC_HANDLER_IRAM=n` + `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y` | the pair costed at 17,052 B of internal heap; and a panic now leaves an ELF on the `coredump` partition instead of a register dump that needs a cable at the door |
| `CONFIG_FREERTOS_USE_TRACE_FACILITY=y` | the per-task stack report — the board's status line had been printing `worst=-` the whole time because this was off |
| `CONFIG_FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y`, `CONFIG_LIBC_LOCKS_PLACE_IN_IRAM=n`, `CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=2048` | the IRAM/stack posture the classic target has had for weeks |
| `CONFIG_EQIVA_SERVE_WS_ROUTE=y` | see below |

Choices behave the same way and needed more than unsetting: the layer asked for
`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y` while the generated file had
`CONFIG_ESP_COREDUMP_ENABLE_TO_NONE=y`, and deleting only the `…FLASH is not set`
line changed nothing. The whole choice trio — both the current and the legacy
`ESP32_ENABLE_COREDUMP_TO_*` names — had to go before kconfig picked the member the
layer asked for.

One rewrite in that same diff is **cosmetic, and looks alarming**. The generated
TinyS3 file carried `CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE=5120` (the name IDF 5.5
uses) together with `CONFIG_NIMBLE_TASK_STACK_SIZE=4096` and
`CONFIG_BT_NIMBLE_TASK_STACK_SIZE=4096` — both renamed away to the first name in
`components/bt/sdkconfig.rename` — and re-configuration rewrote all three to 5120.
That is not the host task growing by 1 KB: the live name wins. Reproduced on a
scratch build directory against the untouched old file, which came back with 5120
and `sdkconfig.h` defining the other two as
`#define CONFIG_BT_NIMBLE_TASK_STACK_SIZE CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE`.
What the layer asked for was in effect all along; the stack size now reads on the
board as `nimble_host` 2,820 B of 5,120 B free.

A second finding, same shape: **which layer files apply is a CMake cache entry**
(`SDKCONFIG_DEFAULTS`), and `eq3_build` does not set it — it passes only
`-D SDKCONFIG=`. `build-tinys3/CMakeCache.txt` reads
`sdkconfig.defaults;sdkconfig.defaults.tinys3`, a set a hand-run `idf.py` left
behind days ago. Some build directories carry a third or fourth layer from `/tmp`.
The script prints the list per directory for exactly that reason.

`CONFIG_EQIVA_SERVE_WS_ROUTE` is now taken in `sdkconfig.defaults.tinys3` on
purpose, and what the board answered with it, one client attached and detached on
purpose (`/eqiva/status` sampled every 3-4 s, `/tmp/eqiva/door_ws_stream.log`):

| | no client | one client | detached again |
|---|---|---|---|
| `internalFree` | 86,491 B | **82,799 B** | 84,051 B |
| `internalLowWater` | 40,896 B | **39,828 B** | 39,828 B |

About **3.7 KB of live internal heap and 1.1 KB at the low-water mark** for one
attached client — not the 9.3 KB check 40 recorded. Check 40's figure is not
wrong, it is a different state: it was measured from a board whose internal heap
had already fallen to 16,072 B mid-session, and the cost that shows up is the
buffering behind a log burst, not the socket. With the board idle the difference
is small and it comes back. What the client does move is the `httpd` task's
stack: 4,444 B free idle → **1,308 B free** with the socket open, which is now the
tightest per-task margin on this board after `IDLE0` (1,172) and `loopTask`
(1,184), and 284 B above the 1,024 B floor this tree warns under.

For the same reason the whole boot is worth recording — the door board, before and
after this update (`/eqiva/status`, first poll after each):

| | before: `eqiva-bolt-decide-2026-12-05-8-`, slot `app1` | after: `eqiva-bolt-decide-2026-12-05-17`, slot `app0` |
|---|---|---|
| `resetReason` | **`panic`**, `resetUnexpected: true` | `software` |
| `internalTotal` | not reported by that build | 355,939 B |
| `internalFree` | 57,159 B | **89,579 B** at first poll |
| `internalLowWater` | 1,124 B | 42,432 B (fresh boot) |
| `psramFree` | not reported | **8,376,908 B** |
| `worst` task stack | `-` (trace facility off) | `IDLE0: 1,172 B` |
| BLE | `host=up`, `-70 dBm` | `host=up`, `-66 dBm`, `registered/confirmed` still true |

~32 KB more internal heap free on the same board, from the config change rather
than the source change — which is the −30 KB Wi-Fi IRAM figure showing up on
hardware that had never had it.

**`psramFree` 8,376,908 B settles a claim that was in the layer file as an
assumption.** `sdkconfig.defaults.tinys3` says the PSRAM "is on this board" while
the same file and `with_ota_8mb.csv` name the package `ESP32-S3FN8`, which is an
8 MB-flash no-PSRAM part; and BENCH.md's two PSRAM figures are the ProS3's 8 MB and
the classic board's 0, never a TinyS3's. So it was unknown, and the three
PSRAM-dependent lines (`SPIRAM_TRY_ALLOCATE_WIFI_LWIP`,
`MBEDTLS_EXTERNAL_MEM_ALLOC`, `BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL`) are now
commented out in that file with that history on them — not because PSRAM is
missing (it is there, 8 MB, working) but because they have never been in effect on
the board in daily use and they are a second change worth its own before/after.
The trap that made this worth writing: `BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL` is
*SPIRAM only*, so on a board without a PSRAM heap the NimBLE host pools (10,752 B)
fail to allocate, the host task does not start, and the board keeps answering over
Wi-Fi while going deaf to the lock — `bleHostUp` is the only thing that says so.

**The web push did not go the way the script prefers.** The board's build-digest
file was unreadable (`board not readable build 49aff88768…`), the per-file path
then failed on its first file — `/assets/components-CWTa4UEH.css.gz: 500 Write
error` — and `ota-eq3.sh` fell back to the whole-image littlefs push (917,504 B),
which the board accepted. Afterwards: `serving this build's bundle (5 assets)` and
`digest 49aff88768754185… matches this build`. Not established: why the single-file
write failed. The candidate worth trying first is space, since
`spiffs.bin 917504 of 917504 bytes (0 % free)` — the littlefs partition on this
target is exactly as large as its image, so writing a changed asset before the one
it replaces is gone has nowhere to go.

### TinyS3 PSRAM placement and shared firmware savings — 2026-12-09

The door board ran the same read-only BLE status poll before and after an
app-only OTA (`app0` → `app1`, new ELF digest prefix `51585113dfa5e24e`).
Both polls returned the lock's `75:01:0B:00` report, with no bolt command.

| Bytes, sampled after the poll | Before | After |
|---|---:|---:|
| Free internal RAM | 86,103 | 136,823 |
| Largest free internal block | 31,744 | 63,488 |
| Internal low-water mark since boot | 39,828 | 92,452 |
| Free PSRAM | 8,376,908 | 8,324,004 |
| App image | 1,851,232 | 1,845,088 |

This frees **50,720 B of internal RAM** in the sampled workload, mostly by
using external RAM. The low-water marks cover different boot durations.
Two simultaneous `/ws` clients subsequently received status, periodic metrics
and pong replies; the internal low-water mark stayed at 92,452 B.

Only `sdkconfig.defaults.tinys3` enables external placement for eligible
network/radio BSS, Wi-Fi/LwIP allocations, mbedTLS and NimBLE host memory.
For an existing build, verify the resolved options with
`scripts/check-sdkconfig-layers.sh build-tinys3`; explicit settings in an old
generated config take precedence over defaults.

Both CPUs use read-only Ethernet/NFC preset tables and share WebSocket
broadcast data without reserving a 128-byte inline array per queued recipient.
The TinyS3 returned identical Ethernet and NFC preset JSON before and after.
MessagePack access-code and reader-credential saves now start at 256 B instead
of 8 KiB and still grow for larger records. Queue depths, task stack sizes,
partition layouts and stored record formats are unchanged.

The classic ESP32 build (`pico32`, PSRAM disabled) went from 1,860,720 to
**1,852,496 B**, leaving 48,048 B in its existing 1,900,544-byte OTA slot.
Its filesystem image passed offline verification. This comparison did not
flash the classic board or measure its runtime heap.

## The classic bench board took the IDLE-stack fix, and the PHY watch closed — 2026-12-11

The section above ended "did not flash the classic board or measure its runtime
heap." This is that flash. `./scripts/ota-eq3.sh --target pico32 --host
10.9.30.65` moved the bench classic ESP32 (`pico32`/`esp32`, no lock registered,
`autoActuation=false`) from `eqiva-bolt-decide-2026-12-05-12` on `app1` to
`eqiva-bolt-decide-2026-12-05-26` on `app0`. The board answered
`{"success":true,"message":"Update Complete"}` to both the littlefs and the app
push, rebooted, and came back at the same address. The slot moved `app1 → app0`
(the inactive slot written, the boot target moved) — the second demonstration of
the A/B machinery on this board family, and the first since the coredump/rollback
work.

- **The IDLE-stack margin is now measured — the bench read "The portal watchdog"
  section was waiting for (line 1932).** Before the push the status reported
  `worst=IDLE1:912B`, the very mark that section recorded: the IDLE task running
  912 B under this tree's own 1,024 B floor, because that image predated
  `CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=2048`. After the push the tightest task is
  `log_ws:1380B` — above the floor — and IDLE1 no longer appears. The 2,048 B idle
  stack is in place and holding with margin, which closes the "not yet flashed or
  re-measured" note.
- **The version moved this time.** The first classic OTA (line 1857) could not move
  the air-visible string — an uncommitted tree reported the same truncated string
  as the tagged build, and the script's refusal had to be waived with
  `--allow-same-version`. Here HEAD is a different commit (`…-26-g3e4503cb`,
  truncated to `…-2026-12-05-26`) from the board's `…-12`, so the version is
  evidence of the update again and no waiver was needed.
- **The per-file web push met a full littlefs and the fallback caught it.** The
  256 KB spiffs partition is exactly as large as its image (`262144 of 262144,
  0 % free`), so after writing the first changed asset there was nowhere to put the
  second: `/assets/components-CWTa4UEH.css.gz: 500 filesystem write failed`. The
  script saw the per-file push had not finished and fell back to the whole-image
  littlefs push, which succeeded. That is the documented "write a changed asset
  before the one it replaces is gone" trap, and the whole-image fallback is now
  proven on hardware rather than only in offline verification.
- **The Ethernet/PHY watch item from the lock refresh is closed.** `3e4503c`
  re-resolved `dependencies.lock`, noted that `espressif/lan867x` and
  `lan86xx_common` had lost their resolved entries, and asked for a re-check
  against the map before the next classic flash that the 47,733 B "Ethernet (esp_eth
  + LAN867x …)" block had not disappeared. This build's map still links it:
  `esp_eth` appears 3,440 times, with `lan86xx_common` (124), the `lan867x` objects
  and the full MAC/PHY set (W5500/DM9051/KSZ8851SNL). The refreshed lock also
  restores both resolved PHY entries. The PHY is being pulled in.

Heap after the push: 96,512 B free / 79,640 B low water of `internalTotal`
259,052 B — healthy, nowhere near the 8,192 B warn line. `internalTotal` shifted
−860 B from the old image's 259,912 B; the static internal-RAM footprint moved
between the `…-12` and `…-26` SDK configurations, which is expected, and the
low water held near 80 KB across both, so this is not a leak signature.

One environment trap surfaced before the build even ran. The first two OTA
attempts died with `cannot find the ESP-IDF toolchain`, then `"cmake" must be
available on the PATH`: a hand-exported `IDF_PATH` gives `idf.py` somewhere to
look but leaves cmake, ninja and the xtensa toolchain off PATH, and it fails
*after* the board's version check and the build announcement. `_eq3_idf.sh` now
falls back to sourcing `$IDF_PATH/export.sh` when `cmake` or `ninja` are missing;
a stripped-environment guard test resolves both.

## The classic bench board took the lazy-jsQR bundle, and the version moved on its own — 2026-12-11

A second OTA the same day moved the bench classic ESP32 (`pico32`/`esp32`, no
lock registered, `autoActuation=false`) from `eqiva-bolt-decide-2026-12-05-26`
on `app0` to `eqiva-bolt-decide-2026-12-05-29` on `app1` — the third A/B flip
demonstrated on this board family. `./scripts/ota-eq3.sh --target pico32
--host 10.9.30.65 --full-web --yes` was the route: the board held the 6-file,
166,931 B bundle and every chunk the new build produces has a new name needing
167,280 B against 95,213 B free, so the per-file route would have met the same
NOSPC wall the −26 push met mid-flight, with stale chunks left behind besides.
Erase plus one 262,144 B write left the board holding exactly this build's 7
files (168,481 B) and zero stale chunks; `webassets-eq3.sh` afterwards exits 0,
"a web push would move nothing". Both pushes answered
`{"success":true,"message":"Update Complete"}`, the board came back at the same
address with 4.9 s of uptime at the first probe, and the app is 1,862,016 of
1,900,544 B (2 % free). No firmware source changed between the −26 build and
this one — the commits in between are a script fix (`5f83edc`), the record and
lock refresh (`f3dab43`), and the web change itself (`d70003e`) — so the image
differs from the −26 image in its version and build stamps.

- **The split bundle measured on the wire.** Initial page load 166,931 →
  122,116 B gz (−26.8 %). The jsQR fingerprint ("binarizer") has 0 hits in the
  served vendor chunk and 0 references in the served `index.html`, while
  `/assets/jsqr-BI8SJA34.js.gz` answers 200 with its 46,365 B when the pairing
  photo flow asks for it — and the fetch now overlaps the photo downscale. The
  UI's own `__VERSION__` reads `d70003e6e6c71770` in the served components
  chunk. Whole-`dist` grew 1,550 B: the split cuts transfer, not flash, so the
  classic target's 128 KB littlefs fit problem — the reason `with_ota_4mb.csv`
  exists — is untouched and stays open. The 256 KB partition now holds 168,481
  B of content, and the next rename will press the same per-file arithmetic
  again; `--full-web` remains the route while chunks keep changing names.
- **The version mechanism, precisely.** IDF v5.5.5's `project()` falls back to
  `git describe` at *configure* time (the tree's own CMakeLists overrides only
  for `^dev` describes), and an incremental build never re-runs cmake — that
  frozen configure-time value is the "stuck" string, and the script's own note
  names the truncation: `…-29-gd70003e6 -> eqiva-bolt-decide-2026-12-05-29`.
  The commit moved the counter (N=28 → N=29) and `touch CMakeLists.txt` forced
  the re-configure; no tag was cut and no waiver was needed. Budget arithmetic,
  refining check 33's "commits do not move this string": true for the 34-char
  `eqiva-onboarding-iphone-2026-12-03`, which consumed the descriptor's whole
  31-character budget, false for today's 28-char tag, which leaves 3 characters
  for `-NN` — commits move the version up to N=99, where the truncation starts
  colliding with N=10.
- **The environment-trap chain the record above opened is closed.** The first
  attempt this time died before any build with `…/idf5.5_py3.12_env/bin/python
  doesn't exist!` — `export.sh` resolves the Python env from
  `IDF_PYTHON_ENV_PATH` or the `~/.espressif` install default, while this
  machine's env lives beside the IDF checkout at `$IDF_PATH/../python_env`
  (py3.12, esptool 4.14.0), and activating it by hand is not enough: `idf.py`
  re-resolves from the variable, not from PATH. `b649cf4` probes the two known
  layouts before sourcing `export.sh`; a stripped-environment dry run (no venv
  activated, no IDF variables but `IDF_PATH`) now builds, cold-verifies the
  image the board runs and exits 0 at "nothing sent". The failed attempt and
  the dry run both left the board untouched. `06b5187` refreshes the
  bundle-size comment in `WebServerManager.cpp` that `d70003e` had made stale.

Heap after the push: 96,728 B free / 79,824 B low water of `internalTotal`
259,052 B — healthy, nowhere near the 8,192 B warn line. Tightest task
`IDLE0:1424B`, above the 1,024 B floor; the −26 image showed `log_ws:1364B` —
a different task, both over the floor. `host=DOWN` before and after: the bench
uplink was already down, and neither the push nor the reboot touches it. The
lock is untouched throughout (`reg=false` before and after) — the script issues
no BLE command, by design.

## The door board's panic got a name, and the name had a fix — IDF 5.5.6, 2026-12-14

The sealed door board (`HK-EQ3-Curte`, 10.9.30.144) was rebooting every 30–90
minutes, and the panic box built for the hunt (C-v2, `b3d225b`) caught ten
consecutive identical deaths (#19–#28): `cause=assert`, caller RA `0x4209190e`
= `npl_freertos_eventq_remove` in NimBLE's FreeRTOS NPL
(`npl_os_freertos.c:438`), always `phase=scan`, always +10…+24 s from a job's
deadline, uptimes from 41 s to 91 m — a per-job race, neither aging nor
warm-up. Mechanism: the NPL implements "remove one event" by draining the
FreeRTOS queue and re-adding everything but the target (its own comment calls
it silly), and the drain is not atomic — a radio ISR on one core raced
`ble_ll_task` on the other, the pre-read count went stale,
`xQueueReceiveFromISR` returned `errQUEUE_EMPTY`, and an over-strict
`BLE_LL_ASSERT` panicked the board. The same file's `eventq_get` already
tolerated that exact condition; the remove path did not. Full evidence and the
banked captures live outside the repo, in `~/eq3-watch/panic-hunt.md`.

Upstream had already fixed it. The esp-nimble series starting at `bdc5010`
"fix(nimble): Add npl locks to avoid race condition" — a *direct child* of the
pin v5.5.5 shipped (`685675c`) — wraps the whole drain in the static
`ble_port_mutex` ISR critical section, tolerates EMPTY with `break` on both
branches, makes the `queued` checks race-aware under a recursive mutex, and
handles a full-queue send with `npl_eventq_lost_event_clear` instead of an
assert. It ships as the NimBLE pin of **IDF v5.5.6** (`71a1fd7`, released
2026-10-16), and is also in v6.1.1 and the current esp-nimble default branch
(`nimble-1.10.0-idf`); the stale `master` branch still carries the bug, which
is how this was nearly missed. No IDF PR is needed for the 5.5.x line — the
fix is already merged there.

Decision (user, 2026-12-14): upgrade the IDF checkout in place rather than
backporting the fix into 5.5.5 — "instead of backporting I'd just upgrade the
idf to that". The compiler does not move: `xtensa-esp-elf` is the same
`esp-14.2.0_20260121` in both tags, and cmake/ninja come from the python env
beside the checkout, so nothing in the compile path changes. `tools/tools.json`
does move, but only for two peripheral tools — `openocd-esp32` to
`v0.12.0-esp32-20260831` and `esp-rom-elfs` to `20260528` — and 5.5.6's
`export.sh` validates every tool in that file at activation, so the first build
attempt died before compiling with `"cmake" must be available on the PATH`:
`export.sh` had failed silently (the build script swallows its output) because
those two versions were not installed. `idf_tools.py install` added them (and
the likewise-missing `riscv32-esp-elf-gdb`), export went green, and the build
restarted. The python env itself (`/home/dlbogdan/esp/python_env`, py 3.12,
`idf_version.txt` 5.5) is a 5.5.x env and stays; `dependencies.lock` is
hash-pinned registry components and `idf: >=5.5.5` in `main/idf_component.yml`
is satisfied by 5.5.6, so dependency resolution does not move (the constraint
was deliberately left at `>=5.5.5` at the time — superseded later the same
day: the manifest floor is now `>=5.5.6`, and the README names 5.5.6 as the
install target). Submodules moved to their v5.5.6 pins, nimble included: `685675c` →
`71a1fd7`.

Pre-upgrade state is archived for rollback: the running image's
`HomeKey-ESP32.bin`/`.elf` plus the pin list are in
`~/eq3-watch/fw-archive/idf555-v34/`, and the IDF tree rolls back with
`git checkout v5.5.5 && git submodule update --init --recursive`. The build is
a full clean rebuild against the new tree; the version moves with the commit
counter as on 2026-12-11 (`eqiva-bolt-decide-2026-12-05-34` → `-35`, no tag
cut).

Results: the push landed at 02:38 UTC — `version=eqiva-bolt-decide-2026-12-05-35`
built from `g8ec94f31`, image 1,871,648 B of the 3,145,728 B slot (40 % free,
+11.6 KB over the 5.5.5 image), slot flipped app0 → app1, board back within
the script's first waits on `bootId 4235022344`, `reset=software`. Heap after
the push 129,735 B free / 85,384 B low of 369,739 — in line with the pre-
upgrade figures (131k/86k), no regression. The panic box banked the OTA
reboot as what it was (`resetReason=software`, `resetUnexpected=false`) while
still holding the #28 capture (`serial=10`, RA `0x4209190e`) for the next
death to overwrite; the logger logged the transition. The fix is confirmed in
the image itself: the ELF carries `npl_eventq_lock` and `npl_eventq_sync`,
symbols that only exist in the fixed NPL. The lock is untouched throughout
(`reg=true` before and after, `auto=off`). The real test is the job cadence:
under 5.5.5 the board died every ~80 jobs, 30–90 min apart, +10…+24 s from a
job's due time, always `phase=scan`. The watcher and the 15-min tripwire keep
banking every death; if the fix holds, `0x4209190e` does not come back.

All three targets are config-ready for 5.5.6: `pico32` and `pros3` reconfigure
clean against the new tree (exit 0), and their config deltas are additive only —
new IDF defaults plus the new NimBLE options, among them
`BT_NIMBLE_SMP_HARDENED_REPAIRING=y` (5.5.6 ships it on by default: a re-pair
that would weaken an existing bond is now refused — normal EQ3 pairing and
reconnect are unaffected), `BT_NIMBLE_SMP_REMOVE_BOND_ON_PAIR_FAIL_AS_CENTRAL=y`
(the historical Central behaviour), and `BT_NIMBLE_DEFER_CONN_EVENTS_UNTIL_CONNECT=y`
(part of the fix series). Nothing the project sets was dropped or renamed; the
GATT-caching memory defaults moved 64 → 8, unused here. The bench build
directories were rebuilt against 5.5.6 the same night so no stale 5.5.5 image
can be flashed by accident.



