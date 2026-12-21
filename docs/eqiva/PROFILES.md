# Profiles: what each board builds, and how its config is assembled

Three boards, one source tree. This file says what differs between them, which of
those differences are decisions and which used to be accidents, and how to keep the
accidents from coming back.

It exists because of a measured finding, not a preference. Comparing the two
ESP32-S3 profiles directly — same SoC, so almost nothing should differ — found
**17 symbols differing out of 2,404 they share**, among them the three per-task
stack sizes this tree raised from measurements: the ProS3 profile was building with
IDF's stock `ipc` 1,280 B, `nimble_host` 4,096 B and `idle` 1,536 B while the other
two carried 3,072 / 5,120 / 2,048. That is the configuration this tree has already
proved unsafe (`ipc0` was found with 312 B of its 1,024 B margin left, and a
`ws_send_task` 312 B under the floor on 2026-12-10), on the bench board where such
a finding is supposed to be noticed first.

## The profiles

| profile | board | SoC | flash | PSRAM | partition table | app slot |
|---|---|---|---|---|---|---|
| `pico32` | ESP32-PICO-D4 bench board | esp32 (dual-core, 240 MHz) | 4 MB embedded, 40 MHz | **none fitted** (`psramFree` 0) | `with_ota_4mb.csv` | 0x1D0000 = 1,900,544 B |
| `tinys3` | Unexpected Maker TinyS3 — **the board in the door** | esp32s3 | 8 MB, 80 MHz | 8 MB quad | `with_ota_8mb.csv` | 0x300000 = 3,145,728 B |
| `pros3` | Unexpected Maker ProS3 bench board | esp32s3 | 16 MB, 80 MHz | 8 MB quad | `with_ota_16mb.csv` | 0x400000 = 4,194,304 B |

Build any of them with `./scripts/flash-eq3.sh --target <profile>` (build and
cold-verify, flash only with a port) or `./scripts/ota-eq3.sh --target <profile>
--host <address>`; both go through `eq3_build` in `scripts/_eq3_idf.sh`.

## How the config is assembled

`scripts/_eq3_profiles.sh` is the one place that says what a profile is: its SoC,
its generated config file, and the layer files it reads, in load order.

```
pico32   sdkconfig.defaults  +  sdkconfig.defaults.esp32
tinys3   sdkconfig.defaults  +  sdkconfig.defaults.esp32s3  +  sdkconfig.defaults.tinys3
pros3    sdkconfig.defaults  +  sdkconfig.defaults.esp32s3  +  sdkconfig.defaults.pros3
```

The rule for what goes in which layer:

- `sdkconfig.defaults` — every profile. The shared policy: the RAM-placement
  switch set, every task stack size that has been measured, mbedTLS, NimBLE roles,
  the diagnostics this tree reads over HTTP.
- `sdkconfig.defaults.<target>` — follows from the **chip**: PSRAM and the
  allocation policy that routes radio/TCP/TLS into it, the coredump partition and
  its paired panic-handler placement, the S3 data cache.
- `sdkconfig.defaults.<board>` — follows from what is **bolted to the board**:
  flash size, partition table, and switches taken or left because of that one
  board. The classic target has exactly one board in this tree, so
  `sdkconfig.defaults.esp32` serves as both.

Three things about ESP-IDF make this fragile, and all three have bitten this tree:

1. **IDF adds only `sdkconfig.defaults` by itself.** `tools/cmake/project.cmake`
   (v5.5.6, lines 668-674) adds that one file and nothing else, so a
   per-target or per-board layer applies only if something names it. Nothing in
   this repository used to: `eq3_build` passed `-D SDKCONFIG=` and nothing else,
   so each `build-*/CMakeCache.txt` carried whatever a hand-run `idf.py -D
   SDKCONFIG_DEFAULTS=...` had left in it. Three build directories, three layer
   sets, none chosen by anything readable. That is fixed, and
   `scripts/check-sdkconfig-layers.sh` now compares each cache against the table
   and prints `DRIFT` when they disagree.
2. **Layers are read first and the generated `sdkconfig.<profile>` on top**, so a
   value written into that generated file once wins forever. Adding a line to a
   layer changes nothing for a symbol the generated file already carries — which is
   how `CONFIG_ESP_WIFI_IRAM_OPT=n` sat uneffectuated on the board in daily use, and
   how the ProS3 kept IDF's stack sizes after the top layer asked for bigger ones.
   The only way to re-derive a profile's config from its layers is to delete the
   generated file (they are gitignored) and let the build recreate it.
3. **A configure step is not automatic.** `idf.py build` does not re-run Kconfig
   when a layer file changes. `eq3_build` compares the layer files against
   `build-*/config/sdkconfig.h` by mtime and forces a `reconfigure` when they are
   newer, because on 2026-12-09 a new option plus its layer line built green with
   the setting simply absent from the build.

## Deliberate divergences, with the reason

These are not drift and should not be synced away.

| what | where | why |
|---|---|---|
| `CONFIG_ESPTOOLPY_FLASHSIZE`, `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME` | per board | The chips differ (4 / 8 / 16 MB) and the tables are not interchangeable — different offsets, so moving a board between them means reflashing, never an OTA. |
| `CONFIG_SPIRAM` and the whole PSRAM allocation policy | S3 layers only | The PICO-D4 module has no PSRAM: it answers `psramFree` 0. `MBEDTLS_EXTERNAL_MEM_ALLOC` and `BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL` follow from that. |
| `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y` | S3 layers only; the classic profile has `...TO_NONE` | `with_ota_4mb.csv` leaves 16,384 B of the 4 MB layout spare, which cannot hold a coredump image. The classic board cannot produce one at all. |
| `CONFIG_ESP_PANIC_HANDLER_IRAM` — `y` on the classic target, `n` on both S3 profiles | top layer / S3 layer | The pairing is measured: with coredump-to-flash on and the handler in IRAM, `components/espcoredump/linker.lf` forces every `core_dump_*` object into internal RAM and costs **17,052 B of heap** (BENCH.md, "Memory"). The classic target has no coredump to pay for and needs the handler in RAM for a readable register dump over the cable. |
| `CONFIG_ESP_INT_WDT_TIMEOUT_MS` 300 vs 800 | IDF per-target default | Left alone: it is IDF's per-SoC value and the classic part's interrupt path is different. A deliberate change here would need a measurement, not a sync. |
| `CONFIG_ESP32_*` / `CONFIG_SOC_*` / brownout levels / console UART vs USB-Serial-JTAG / `CONFIG_PN532_*` pins | generated from the target and the board's Kconfig | The chip and the wiring. |
| Wi-Fi RX/BA/TX buffer counts | `sdkconfig.defaults.esp32` vs shared/S3 layers | TX is static 16 on every target and TCP send window is 11.5 KB everywhere. The classic target overrides RX pools and BA window to 6/8/4 because it has no PSRAM and ~257 KB internal RAM; S3 uses shared 8/16/6. Station/AP HT20 bandwidth and the 11 dBm TX cap are now common firmware behavior (`HomeKitLock.cpp` / `main.cpp`), not layer symbols. |

## What the 2026-12-10 sync changed

Method first, because the result is only trustworthy with it: each profile was
configured from scratch into a scratch build directory with a scratch config file
(`idf.py -B /tmp/... -D SDKCONFIG=/tmp/... -D SDKCONFIG_DEFAULTS="<the table>"
reconfigure`), and the resulting config was diffed symbol-by-symbol against the
generated file the profile had been using. Every difference below is a reviewed
difference, not an assumption about what the layer edits "should" do. Only then were
the generated files deleted and rebuilt.

| profile | changed | detail |
|---|---|---|
| `tinys3` — the door board | **nothing** | Zero effective changes. The layer consolidation moved 11 symbols that were byte-identical duplicates out of its board layer into the target layer, and the config came out the same. No OTA is implied by this work, and the board in the door was not touched. |
| `pico32` | 2 | `CONFIG_ESP_ERR_TO_NAME_LOOKUP` n → y; `CONFIG_FREERTOS_ISR_STACKSIZE` 1,536 → 2,096 (IDF's own value when coredump-ELF is on, pinned so one target is not 560 B of ISR stack away from the others). |
| `pros3` | 12 | The three measured stack sizes finally land (`ipc` 1,280 → 3,072, `nimble_host` 4,096 → 5,120, `idle` 1,536 → 2,048, plus IDF's legacy duplicates of each); `CONFIG_EQIVA_SERVE_WS_ROUTE` n → y, so `ota-eq3.sh` can verify a push to that board instead of skipping its own checks; `CONFIG_ESP_ERR_TO_NAME_LOOKUP` n → y; `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` n → y (it had been TinyS3-only for no measured reason); `CONFIG_ESP_WIFI_RX_BA_WIN` 16 → 6 and `CONFIG_LWIP_TCP_OOSEQ_MAX_PBUFS` 0 → 4, pinned to what the two boards in use carry. |

Two of those deserve the mechanism written down, because neither was ever chosen.
`components/esp_wifi/Kconfig` defaults the Rx block-ack window to 6, and to 16 when
`(SPIRAM_TRY_ALLOCATE_WIFI_LWIP && !SPIRAM_IGNORE_NOTFOUND)`; `components/lwip/Kconfig`
defaults the out-of-order TCP queue to 4, and to 0 under the same condition.
`SPIRAM_IGNORE_NOTFOUND` in turn `depends on !SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`
(`components/esp_psram/Kconfig.spiram.common:51`) — so the profile that had
BSS-in-PSRAM off got the PSRAM-conditional radio values and the one that had it on
did not, with no layer naming any of it. IDF's own help text for that option says as
much: *"when SPIRAM_IGNORE_NOTFOUND is enabled, some WIFI related configs will be
set to the default value used when SPIRAM is disabled."* Both tunings are now
explicit in `sdkconfig.defaults`, at the values the working boards run. Raising the
door board's Rx window to IDF's 16 is a radio change to measure on that board, not a
hygiene change to slip into a sync.

## Verified, after rebuilding all three

The three profiles were then built through `eq3_build` with the generated configs
deleted, so they were re-derived from the layers:

- `scripts/check-sdkconfig-layers.sh` reports **`0 not in effect`** for each profile,
  and each build cache's layer set now matches `scripts/_eq3_profiles.sh`.
- Each adopted `sdkconfig.<profile>` is **byte-identical to the scratch config that
  was reviewed first**, so the builds contain exactly the differences the diff
  promised and nothing else.
- Same-SoC drift went from **17 symbols to 5**, and all five are flash size and
  partition table: `CONFIG_ESPTOOLPY_FLASHSIZE`, its two choice members, and
  `CONFIG_PARTITION_TABLE_*_FILENAME`. Nothing else distinguishes the two ESP32-S3
  profiles any more.
- Across all three profiles, 90 of the 1,773 shared symbols still differ, and every
  group is the chip's own doing: 35 `CONFIG_SOC_*`, 14 console/USB/eFuse/brownout,
  11 IDF legacy duplicates and per-target BLE defaults (`BT_NIMBLE_HS_FLOW_CTRL`
  `depends on !SOC_ESP_NIMBLE_CONTROLLER` and `default y if IDF_TARGET_ESP32`;
  `BT_NIMBLE_ENABLE_CONN_REATTEMPT` `default y if ... IDF_TARGET_ESP32S3`), 6
  PSRAM-dependent, 6 geometry, 4 `CONFIG_PN532_*` pins, 3 coredump pairing. The last
  oddity worth naming is `SPI_FLASH_SUPPORT_TH_CHIP`, n on the classic target and y
  on the S3s, whose own Kconfig comment says *"ESP32 doesn't usually use this chip,
  default n to save iram"*.

Sizes, and what the sync cost:

| profile | app `.bin` | slot | free | change |
|---|---:|---:|---:|---|
| `pico32` | 1,861,504 B | 1,900,544 B | **39,040 B (2 %)** | +9,216 B, all of it the error-name table |
| `tinys3` | 1,858,928 B | 3,145,728 B | 1,286,800 B (40 %) | unchanged, as the diff said it would be |
| `pros3` | 1,858,928 B | 4,194,304 B | 2,335,376 B (55 %) | +13,920 B: the error-name table and the `/ws` route. The three larger stacks are heap, not flash |

That first row is the one to watch: `pico32` had 48,256 B free before the sync and has
39,040 B after it, because a shared switch — error-code names — is paid for by the
target with the least room. It still fits, with 2 % of the slot spare, and that number
is what any further addition to `sdkconfig.defaults` has to fit inside.

## Checking it, and adding a board

```
./scripts/check-sdkconfig-layers.sh              # every build-*/ directory
./scripts/check-sdkconfig-layers.sh build-tinys3
```

It reports symbols the layers name that the built config does not carry, symbols
whose value disagrees, and now the layer set itself against
`scripts/_eq3_profiles.sh`. It should report `0 not in effect` per profile.

To add a fourth board: write `sdkconfig.defaults.<name>` with only flash size,
partition table and fitted-hardware switches; add the profile to
`scripts/_eq3_profiles.sh` (`eq3_profile_target`, `eq3_profile_layers`); then
configure it into a scratch directory with a scratch config file and read the diff
before letting it near a board.

**Not covered:** `.github/workflows/esp32.yml` builds the upstream matrix
(`esp32`, `esp32c3`, `esp32c6`, `esp32s3`) with `sdkconfig.defaults` only — no
target or board layer — so CI proves the base layer compiles for four SoCs and
proves nothing about the three profiles above, and no workflow runs
`check-sdkconfig-layers.sh`. Closing that gap is open work.
