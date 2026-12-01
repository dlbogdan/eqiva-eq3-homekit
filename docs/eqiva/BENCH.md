# Milestone 1 bench plan and results

Nothing in this file is a measurement yet: every result cell is empty on
purpose, and a cell is only filled with a number that came off the bench.

## Setup to record once

| Item | Value |
| --- | --- |
| Board | ESP32-S3-DevKitC-1-N16R8 (not yet wired) |
| Lock 1 serial / firmware | not recorded |
| Lock 2 serial / firmware | not recorded |
| Lock firmware versions (`application_version` per lock) | not recorded |
| Wi-Fi RSSI at bench position | not recorded |
| Power source and current measurement | not recorded |

## How a run is executed

```sh
idf.py -p /dev/cu.usbmodem* flash monitor

# diagnostics (web credentials as configured)
curl -u "$USER:$PASS" -k https://<board>/eqiva/status

# register a Key Card (pairing mode first: hold the lock's open button 5 s)
curl -u "$USER:$PASS" -k -X POST -d '{"card":"M...K...NEQ...","name":"ESP_HOMEKIT"}' \
     https://<board>/eqiva/pair

# actuation and reads
curl -u "$USER:$PASS" -k -X POST -d '{"action":"lock"}'   https://<board>/eqiva/action
curl -u "$USER:$PASS" -k -X POST -d '{"action":"unlock"}' https://<board>/eqiva/action
curl -u "$USER:$PASS" -k -X POST -d '{"action":"status"}' https://<board>/eqiva/action

# poll interval (0 = command only) and the held-link diagnostic mode
curl -u "$USER:$PASS" -k -X POST -d '{"pollIntervalSec":300}'  https://<board>/eqiva/settings
curl -u "$USER:$PASS" -k -X POST -d '{"persistentLink":true}'  https://<board>/eqiva/settings
```

Every session already logs one line with all stage timings, the RSSI pair and
the outcome (`EqivaBle`), so the serial log is the primary record and
`/eqiva/status` is the cross-check between runs.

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
block, internal low water since boot, and the BLE worker's remaining stack in
words. A milestone is only closed if the low water does not fall between runs
and the worker never drops below 1 KiB free.

| Point in sequence | internal free | largest block | low water | worker stack free |
| --- | --- | --- | --- | --- |
| boot, idle | | | | |
| after 1 session | | | | |
| after 100 sessions | | | | |
| after 5 min soak with polling | | | | |

## Lock battery

Idle current and the battery drain across an idle period versus a 300 s polling
period, with the lock firmware version recorded next to each figure.
