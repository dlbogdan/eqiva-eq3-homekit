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

Resolved configuration still carries upstream defaults that do not fit the
ESP32-S3-DevKitC-1-N16R8: `CONFIG_ESPTOOLPY_FLASHSIZE="4MB"` and no
`CONFIG_SPIRAM`. Those belong to the EQIVA configuration work, not to this
baseline, and are tracked in `docs/eqiva/PLAN.md`.
