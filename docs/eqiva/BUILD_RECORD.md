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
| 2026-12-01 | same, target `esp32` with upstream `with_ota.csv` | Builds but does not fit in practice: app `0x1dee50` (1,960,528 B) of a 1,966,080 B partition, 4,528 B free |

Image sizes matter here because enabling Bluetooth costs roughly the space the
upstream 4 MB dual-OTA layout can spare, and it cannot spare much: the classic
ESP32 build leaves under 5 KB. See `docs/eqiva/PLAN.md` for the layout options
that follow from that.

## Configuration as resolved for the bench target

`sdkconfig.defaults` plus `sdkconfig.defaults.esp32s3` (both tracked) resolve to:

```
CONFIG_IDF_TARGET="esp32s3"
CONFIG_ESPTOOLPY_FLASHSIZE="16MB"
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="with_ota_16mb.csv"
CONFIG_SPIRAM=y, CONFIG_SPIRAM_MODE_OCT=y
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y, central only, MAX_CONNECTIONS=1
CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y
CONFIG_FREERTOS_HZ=1000
```

`CONFIG_ESP_COEX_SW_COEXIST_ENABLE` is asserted explicitly in
`sdkconfig.defaults` and confirmed in the resolved `sdkconfig` with Bluetooth
enabled, as the architecture brief requires.
