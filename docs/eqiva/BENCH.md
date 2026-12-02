# Milestone 1 bench plan and results

Nothing in this file is a measurement yet: every result cell is empty on
purpose, and a cell is only filled with a number that came off the bench.

## Setup to record once

| Item | Value |
| --- | --- |
| Board | Unexpected Maker ProS3 (ESP32-S3, 16 MB quad flash, 8 MB **quad** PSRAM), powered from USB-C |
| Lock 1 serial / firmware | not recorded |
| Lock 2 serial / firmware | not recorded |
| Lock firmware versions (`application_version` per lock) | not recorded |
| Wi-Fi RSSI at bench position | not recorded |
| Power source and current measurement | not recorded |

## How a run is executed

```sh
idf.py -p /dev/cu.usbmodem* flash monitor

# The TinyS3 bench firmware serves plain HTTP on port 80. The boot log
# reports the port if TLS is enabled or a different port is configured.
B=http://<board-ip>

curl -s $B/eqiva/status | python3 -m json.tool

# register a Key Card (pairing mode first: hold the lock's open button 5 s)
curl -s -X POST -d '{"card":"M...K...NEQ...","name":"ESP_HOMEKIT"}' $B/eqiva/pair

# actuation and reads
curl -s -X POST -d '{"action":"lock"}'   $B/eqiva/action
curl -s -X POST -d '{"action":"unlock"}' $B/eqiva/action
curl -s -X POST -d '{"action":"status"}' $B/eqiva/action

# poll interval (0 = command only) and the held-link diagnostic mode
curl -s -X POST -d '{"pollIntervalSec":300}'  $B/eqiva/settings
curl -s -X POST -d '{"persistentLink":true}'  $B/eqiva/settings
```

The boot log is the primary record: opening the serial port resets the chip and
it prints the app's log from the start (see `BUILD_RECORD.md`). A capture script
is enough; no monitor or buttons.

Every session already logs one line with all stage timings, the RSSI pair and
the outcome (`EqivaBle`), so the serial log is the primary record and
`/eqiva/status` is the cross-check between runs.

## Log file convention

One file per board and role, overwritten by the next run, all in `/tmp/eqiva`:

    /tmp/eqiva/tinys3_build.log   /tmp/eqiva/tinys3_flash.log   /tmp/eqiva/tinys3_boot.log
    /tmp/eqiva/esp32_build.log    /tmp/eqiva/esp32_flash.log    /tmp/eqiva/esp32_boot.log
    /tmp/eqiva/pros3_build.log    /tmp/eqiva/pros3_flash.log    /tmp/eqiva/pros3_boot.log

Board names: `tinys3` (TinyS3, `/dev/cu.usbmodem2101`), `esp32` (classic WROOM-32,
`/dev/cu.wchusbserial210310`), `pros3` (ProS3). No timestamped or per-experiment
variants: a run replaces the previous one, and whatever matters from a log is
written into `BUILD_RECORD.md` before the next run overwrites it. Durable
binaries, such as the original firmware image of the classic board, are never in
`/tmp`: they live in `~/Dev/eqiva-bench/` with a `SHA256SUMS`.

Before starting a long run, share the files to follow, for example:

```sh
tail -F /tmp/eqiva/tinys3_build.log /tmp/eqiva/tinys3_flash.log /tmp/eqiva/tinys3_boot.log
```

On the TinyS3, `--before usb_reset --after watchdog_reset` successfully flashed
the app without touching the board. When it is already in the ROM loader, use
`--before no_reset`. `--after hard_reset` left the TinyS3 in the ROM loader
during the recovery run; `waiting for download` confirms that state.

## Acceptance checks

| # | Check | Pass criterion | Result |
| --- | --- | --- | --- |
| 1 | Key Card registration | pairing accepted, `/eqiva/status` reports `credentialConfirmed`, lock shows a new user | not run |
| 2 | Credential survives reboot | after reset, a status read authenticates without re-pairing | not run |
| 3 | Status read | lock status matches the physical bolt position | not run |
| 4 | Lock/unlock over a fresh session | command accepted **and** a terminal status observed | not run |
| 5 | Physical button change | seen at the next poll, no phantom command issued | not run |
| 6 | Reconcile rule | request for the state already held costs a read, no motor sound | not run |
| 7 | Link failure honesty | lock out of range gives a stage/error pair, state stays at last verified value, never jammed | not run |
| 8 | Rejected credential | wrong key gives `AuthenticationFailed`, state reported unknown | not run |
| 9 | Power loss mid-pairing | pending credential recovers or is discarded, no silent slot burn | not run |
| 10 | Wi-Fi stays up | HomeKit reachable during every BLE job | not run |

## Stage timings to collect

Per action (`status`, `lock`, `unlock`, `pair`), 20 runs each, all with Wi-Fi
associated: scan / connect / discover / subscribe / sessionInit / action /
close / total, plus BLE and Wi-Fi RSSI. Record median, p95 and worst, and the
stage each failure happened in.

| Action | n | scan | connect | discover | subscribe | init | action | close | total | failures by stage |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| status | | | | | | | | | | |
| lock | | | | | | | | | | |
| unlock | | | | | | | | | | |
| pair | | | | | | | | | | |

## Connection strategy comparison

Same sequence, three configurations, as the brief requires:

| Configuration | Median total | Internal heap low water | Leak over 100 runs | Result |
| --- | --- | --- | --- | --- |
| short session, Wi-Fi associated | | | | not run |
| persistent connection held | | | | not run |
| short session, Wi-Fi temporarily off | | | | not run |

## Memory

Reported by `/eqiva/status` under `memory`: internal free, largest internal
block, internal low water since boot, and the BLE worker's minimum free stack.
All values are bytes on ESP-IDF, including the legacy `workerStackFreeWords`
field. A milestone is only closed if the low water does not fall between runs
and the worker never drops below 1 KiB free.

| Point in sequence | internal free | largest block | low water | worker stack free |
| --- | --- | --- | --- | --- |
| TinyS3 boot, Wi-Fi associated, before registration (second LAN check) | 69,227 B | 31,744 B | 39,828 B | 12,796 B |
| after 1 session | | | | |
| after 100 sessions | | | | |
| after 5 min soak with polling | | | | |

## Lock battery

Idle current and the battery drain across an idle period versus a 300 s polling
period, with the lock firmware version recorded next to each figure.
