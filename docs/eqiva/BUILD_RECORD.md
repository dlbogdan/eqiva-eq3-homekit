# Build record

Every firmware image this project ships must be traceable to one entry here.

## Current base

| Item | Value |
| --- | --- |
| Upstream | `https://github.com/rednblkx/HomeKey-ESP32` |
| Base tag | `v0.9` |
| Base commit | `1bc425ff69b6627f5669b2a0a2d7fdeafe7454fc` (2026-09-22) |
| Work branch | `eqiva` |
| Fork remote | `origin` -> `https://github.com/dlbogdan/HomeKey-ESP32` (not pushed yet) |
| Fork commits carried | none: the base is clean upstream `v0.9` by decision |

The owner's fork (`dlbogdan/HomeKey-ESP32`, `main` at `0f766e2`) was inspected and
deliberately not used as the base: it branches from upstream `33f704f`
(2026-05-11) and is 209 commits behind `v0.9`. Its additions are GPIO gate
control plus an NFC "None" reader option and a pause/unknown safety patch; none
of the three is on the EQIVA path, and the delta would have been the least
tested part of the base.

Submodules pinned by `v0.9` and used for the builds below:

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
| ESP-IDF | v5.5.5 | `~/.espressif/v5.5.5/esp-idf` |
| Activation | `source ~/.espressif/tools/activate_idf_v5.5.5.sh` | |
| C compiler (esp32/s3 Xtensa) | `xtensa-esp-elf-gcc` crosstool-NG esp-14.2.0_20260121, GCC 14.2.0 | |
| CMake | 3.30.2 | `~/.espressif/tools/cmake/3.30.2` |
| Ninja | 1.12.1 | `~/.espressif/tools/ninja/1.12.1` |
| Python | 3.14.0 (IDF venv) | |

`v0.9` declares `idf: >=5.5.5` in `main/idf_component.yml` and its
`dependencies.lock` pins 5.5.5; upstream CI builds with `v5.5.5`. The locally
pre-existing ESP-IDF v5.5.4 fails dependency solving for this base, so v5.5.5
was installed with `eim` rather than relaxing the version constraint.

## Commands

```sh
source ~/.espressif/tools/activate_idf_v5.5.5.sh
idf.py set-target esp32s3
idf.py build

# Protocol layer, no hardware needed
cmake -S test/host -B build-host && cmake --build build-host
./build-host/eqiva_host_tests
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
the current EQIVA app; the board's original 4 MB image was backed up first to
`/tmp/eqiva/classic-original.xgclW7`.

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
On the TinyS3 there is 38 % free in the slot. Removing the diagnostics is not
optional if milestone 1 is to be demonstrated on a 4 MB classic module.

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
