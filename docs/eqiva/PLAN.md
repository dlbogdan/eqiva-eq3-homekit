# Plan and status

Milestones come from the project brief in `eqiva-homekit-esp32-architecture.md`.
Each line records the state of the code, not of the hardware: bench milestones
cannot be closed without the locks in hand.

## Code map

| Area | Location | State |
| --- | --- | --- |
| EQIVA protocol core: crypto, framing, messages, session, Key Card parsing | `components/eqiva` | Implemented, host-verified |
| Host vectors and tests against the keyble reference | `test/host` | 177 checks, passing |
| NimBLE central and session runner | `components/eqiva_ble` | In progress |
| Lock controller: queue, deadlines, polling, state cache, freshness | `main/EqivaController.cpp` | Planned |
| Registration and credentials in NVS | `main/ConfigManager.cpp`, `eqiva_config_t` | Planned |
| HomeKit wiring (target submit, verified current state) | upstream `LockManager` / `HomeKitLock` via the event bus | Planned, no upstream HomeKit code changes expected |
| Bench diagnostics: stage timings, error codes, heap, RSSI | inside the runner plus a status endpoint | Planned |
| Browser onboarding (photo/manual code, LAN handoff) | `data/` Svelte portal + JSON API | Milestone 3 |
| NFC unlock intent, MQTT telemetry | upstream `NfcManager`, `MqttManager` | Milestone 4 |

## Configuration work still owed by the base

The base still resolves upstream defaults that do not match the target board:

- `CONFIG_ESPTOOLPY_FLASHSIZE` must become 16 MB for the S3-DevKitC-1-N16R8.
- `CONFIG_SPIRAM` and the PSRAM allocations policy need enabling and a decision
  about which allocations may leave internal RAM.
- `CONFIG_BT_ENABLED` plus NimBLE must be turned on, then
  `CONFIG_ESP_COEX_SW_COEXIST_ENABLE` has to be re-checked in the *resolved*
  configuration with Bluetooth actually enabled, together with the Wi-Fi/BLE
  task placement on the two cores.
- Partition table `with_ota.csv` stays as upstream so existing OTA layouts are
  not disturbed; revisit if the image outgrows 1.875 MB.

## Milestone 1: pairing and reconnect bench

Exit condition: on one lock, Key Card registration, credentials surviving a
reboot, status reads and lock/unlock over fresh sessions, all with Wi-Fi
associated. Plus a measured comparison of persistent connection, short sessions
in station mode, and short sessions with Wi-Fi temporarily off. NFC and MQTT
stay off.

Prerequisites in code: runner with stage timings and error codes, NVS credential
storage, a bench trigger (serial console and/or HTTP API), heap and RSSI
reporting.

Not started: anything measured. Results go in `docs/eqiva/BENCH.md` once there
is hardware behind them.

## Milestone 2: native HomeKit

Wire HomeKit target changes to the controller and verified current state back to
HomeKit. Tests: two rapid commands, a command during a poll, the vendor app
holding the only connection, an ambiguous motor timeout. Acceptance includes
HomeKit staying reachable during BLE work and never publishing a guessed state.

## Milestone 3: browser onboarding and soak

Photo and manual-code onboarding on the owner's iPhone, recovery paths for a
failed Wi-Fi join, dropped wizard page, pairing-mode timeout and power loss
after registration. Then at least 100 short status sessions with timestamps,
including a real five-minute soak on both locks, watching for leaked BLE links,
declining internal heap, and physical-button changes appearing at the next poll.

## Milestone 4: optional adapters

NFC configuration and MQTT telemetry each enabled separately, repeating the
remote HomeKit and memory checks with each on and with the broker unreachable.

## Open decisions to settle with the owner

1. Board for the first bench build: the brief names ESP32-S3 with PSRAM, the
   existing HomeKey deployment is classic ESP32. The build keeps both targets
   compilable; the bench needs one board physically.
2. Whether the classic ESP32's tighter internal RAM is acceptable for the
   NimBLE + HomeSpan combination or the S3 becomes the only supported target.
3. Registration slot policy when all lock user slots are full: report and stop,
   or offer a slot-replacement flow (the protocol's evidence for "no free slot"
   is still unverified).
