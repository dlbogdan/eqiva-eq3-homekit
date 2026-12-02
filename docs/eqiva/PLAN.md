# Plan and status

Milestones come from the project brief in `eqiva-homekit-esp32-architecture.md`.
Each line records the state of the code, not of the hardware: bench milestones
cannot be closed without the locks in hand.

## Code map

| Area | Location | State |
| --- | --- | --- |
| EQIVA protocol core: crypto, framing, messages, session, Key Card parsing | `components/eqiva` | Implemented, host-verified |
| Host vectors and tests against the keyble reference | `test/host` | 177 checks, passing |
| NimBLE central and session runner: scan, connect, discover, subscribe, fragment/ack pacing, per-stage timings | `components/eqiva_ble` | Implemented; host synced and scan/timeout exercised on TinyS3, never yet against a lock |
| Lock controller: job queue with expiry, reconcile-before-command, poll interval, verified-state cache, heap and stack watermarks | `main/EqivaController.cpp` | Queue, poll arming, snapshot and heap/stack sampling exercised on TinyS3; not exercised against a lock |
| Registration and credentials in NVS, staged before pairing and committed on confirmation | `main/EqivaStore.cpp`, namespace `eqiva_locks` | Staging, rollback after a failed session, and clearing exercised on TinyS3; not exercised against a lock |
| HomeKit wiring (hardware action -> reconcile, verified state -> `LOCK_UPDATE_STATE`) | upstream `LockManager` / `HomeKitLock` via the event bus | Implemented. Upstream was untouched until 2026-12-02, when one line in `LockManager::setTargetState` had to change: it stamped every publish `INTERNAL`, so a Home app press could not be told from the boot notification and the gate had to refuse all three together. It now carries the real `Source`. |
| Bench diagnostics: stage timings, error codes, heap, RSSI | `GET /eqiva/status`, `POST /eqiva/action`, `/eqiva/pair`, `/eqiva/settings`, `/eqiva/forget` | All exercised on TinyS3 except actuation; `pair`/`action` only ever against an address no lock owns |
| Browser onboarding (photo/manual code, LAN handoff) | `data/` Svelte portal + JSON API | Partly started, ahead of plan at the owner's request: a **Register a lock** card lives at `/eqiva`, decoding the Key Card QR on the phone (camera sheet plus paste fallback), driving `/eqiva/pair`; **Reset Lock** sits in Misc -> Quick Actions and drives `/eqiva/forget`; opening the bare address while nobody is paired lands on `/eqiva`. The captive portal is **Wi-Fi onboarding only** - measured on an iPhone, iOS presents it in a window that cannot open a camera sheet - and `/eqiva` is now served on the access point so a phone joined to it can reach the pairing page in Safari. Wi-Fi onboarding itself is upstream's. Rest of Milestone 3: the other EQIVA portal pages. |
| NFC unlock intent, MQTT telemetry | upstream `NfcManager`, `MqttManager` | Milestone 4. `nfcReaderType` now has a `none` value (3), which stops the reader task, claims no pins and leaves the board HomeKit-only; that is the intended milestone 1 configuration and has not been run on hardware yet |

## Configuration state

Resolved in `sdkconfig.defaults` plus the new `sdkconfig.defaults.esp32s3`, and
confirmed in the resolved `sdkconfig` of an `esp32s3` build:

| Symbol | Value |
| --- | --- |
| `CONFIG_BT_ENABLED` | y |
| `CONFIG_BT_NIMBLE_ENABLED` | y |
| `CONFIG_BT_NIMBLE_ROLE_CENTRAL` | y, peripheral/observer/broadcaster off |
| `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` | 1 |
| `CONFIG_BT_NIMBLE_SM_LEGACY` / `SM_SC` | n (EQIVA authenticates at the application layer) |
| `CONFIG_ESP_COEX_SW_COEXIST_ENABLE` | y, asserted explicitly rather than trusted from its default |
| `CONFIG_ESPTOOLPY_FLASHSIZE` | 16MB on S3, 4MB elsewhere |
| `CONFIG_SPIRAM`, `CONFIG_SPIRAM_MODE_QUAD` | y on S3, quad mode, with `MALLOC_ALWAYSINTERNAL=4096` and 32 KB of internal RAM reserved |

Still open: whether the classic ESP32 target keeps working with Bluetooth
enabled. It compiles, but the app measures 1,960,528 B against upstream's
1,966,080 B dual-OTA partition: 4,528 B free, so any further code breaks the
4 MB boards. The options are a single-app (no OTA) layout on 4 MB, moving the
EQIVA work to 16 MB boards only, or shrinking the image (Arduino-ESP32 and
HomeSpan both carry weight that the BLE path does not need). Whether any
allocation actually has to move to PSRAM is still to be measured.

The partition table is now per target: `with_ota.csv` (4 MB, unchanged) for
classic ESP32 and `with_ota_16mb.csv` (4 MB per app slot) for S3. The two are
**not** OTA-compatible with each other — offsets differ — so a device running
the 4 MB layout must be reflashed, never OTA-updated, into the 16 MB layout.

## NimBLE API notes for ESP-IDF v5.5.5

Learned the hard way while compiling `components/eqiva_ble`; recorded so the
same three mistakes are not repeated:

- Disconnecting a connection is `ble_gap_terminate(conn_handle, reason)`. There
  is no `ble_gap_disconnect()` in this NimBLE copy.
- The descriptor discovery callback takes an extra `uint16_t chr_val_handle`
  (`ble_gatt_dsc_fn`), and the write-completion callback takes a non-const
  `struct ble_gatt_attr *`.
- This NimBLE copy ships no `ble_hs_err_to_name()`; the runner names the host
  error codes it can actually hit itself, and logs the numeric code alongside.
- Wi-Fi signal during a BLE job comes from `esp_wifi_sta_get_ap_info()`.

## State policy decisions
These are the behaviours the acceptance criteria talk about, as implemented:

- **Reconcile before commanding, and only for a request.** A target-state change
  becomes a status read first; the command is only sent when that fresh read says
  the bolt is not where it should be. `HW_ACTION` now carries the *origin* of the
  target state (`LockManager::Source` was already in the event struct but every
  publish stamped it `INTERNAL`), so the board can tell a Home app button press
  from its own housekeeping. The `HW_ACTION` that `LockManager::begin()`
  publishes at boot carries `INTERNAL` and costs a read, not a motion; one that
  comes from HomeKit, an NFC tag or MQTT is a named request and actuates.
  `Settings::autoActuation` (default off) is the extra switch that also lets the
  board's own housekeeping - boot, the momentary re-lock timer - move the bolt.
- **Only lock-reported status is published.** `LOCK_UPDATE_STATE` is published
  from a completed session that carried a `STATUS_INFO`, never from a guess.
- **Link failure is not a fault.** Unreachable, timeout or lost-link keeps the
  last verified observation and shows up as age plus an error code in
  `/eqiva/status`. It is never mapped to jammed.
- **A rejected credential voids the observation.** `AuthenticationFailed` or a
  replay reports the lock as unknown and flags `credentialSuspect` until a
  session authenticates again.
- **Pairing is written before it is sent.** The candidate user key goes to NVS
  as a *pending* record before `PAIRING_REQUEST` leaves, so a reboot after the
  lock committed the slot still knows the key; the first session that
  authenticates with it converts the record to confirmed. A pair that failed
  before the request was written is discarded.
- **Stale commands are dropped.** A queued command older than 15 s is not
  executed: a lock command that arrives minutes after the request is worse than
  none.
- **Credentials stay out of the configuration JSON.** They live in their own NVS
  namespace, and only redacted fields are exposed over HTTP. Without flash
  encryption that NVS is plain text like the rest of the configuration, which is
  a real consideration for a lock credential and is listed as an open decision.

## Milestone 1: pairing and reconnect bench

Exit condition: on one lock, Key Card registration, credentials surviving a
reboot, status reads and lock/unlock over fresh sessions, all with Wi-Fi
associated. Plus a measured comparison of persistent connection, short sessions
in station mode, and short sessions with Wi-Fi temporarily off. NFC and MQTT
stay off.

Prerequisites in code: the runner with per-stage timings and error codes, the
NVS credential store, the worker with queue expiry and polling, and a bench
trigger over HTTP (`/eqiva/status`, `/eqiva/action`, `/eqiva/pair`,
`/eqiva/settings`) are all implemented for `esp32s3`. Heap, stack watermarks and
RSSI come out of `/eqiva/status` and the per-session log line.

Measured so far, on the TinyS3 bench board with a real lock: Key Card
registration succeeded and the credential was confirmed (user id 4, also visible
in the vendor app); the credential authenticates again after an unplug and after
an app-only re-flash; status reads match the bolt; and both lock and unlock
completed with a terminal status reported. BENCH checks 1, 2, 3, 7, 10 and 11
pass. Not measured yet: the physical-button and rejected-credential cases, the
timing and 100-session memory tables, and the persistent-link comparison. Results
go in `docs/eqiva/BENCH.md`, which already carries the run commands, the
acceptance checks and the tables.

Prerequisite discovered the hard way on 2026-12-02: `EqivaStore::Settings
::autoActuation`, off by default, is what stops the lock layer's own
target-state broadcasts - including the boot notification, which carries
`targetState=LOCKED` - from commanding the bolt. Before it existed, every board
restart with the bolt unlocked locked the door about twenty seconds later, which
happened twice for real. It has to stay off, or be split, before HomeKit control
is wired up: `LockManager` labels the source of every published action
`INTERNAL`, so HomeKit and the boot notification are indistinguishable today.
Carrying the real source through `setTargetState`, so HomeKit may actuate while
boot and the momentary re-lock timer stay read-only, is a milestone 2 task, not
later polish.

Open follow-up created by the first registration: the lock closed its link right
after the pairing answer, so `USER_NAME_SET` never got its `USER_INFO`, and the
lock lists the credential as an unnamed `user 4`. Setting the name needs a second
session that authenticates with the credential that now exists.

## Milestone 2: native HomeKit

Wire HomeKit target changes to the controller and verified current state back to
HomeKit. Tests: two rapid commands, a command during a poll, the vendor app
holding the only connection, an ambiguous motor timeout. Acceptance includes
HomeKit staying reachable during BLE work and never publishing a guessed state.

Both halves of that wiring turned out to be upstream paths that already exist and
are now provably distinguishable, so the milestone is smaller than it looked:

- a Home app button press goes `LockTargetState::update()` ->
  `LOCK_TARGET_STATE_CHANGED` (source `HOMEKIT`) -> `LockManager::setTargetState`
  -> `HW_ACTION`, which the controller listens to;
- a lock-reported state goes `LOCK_UPDATE_STATE` -> `LockManager` ->
  `LOCK_STATE_CHANGED` -> the HomeKit characteristic, and that path publishes no
  `HW_ACTION` at all, so a reported state cannot loop back into a command.

What was missing was that `setTargetState` stamped every publish `INTERNAL`,
which made a button press indistinguishable from the boot notification and the
momentary re-lock timer, and forced the safety gate to refuse both together. It
now forwards the real source. `overrideState` deliberately keeps stamping
`INTERNAL`: it reports state, it does not ask for motion, and the HomeKit service
constructor publishes one at startup carrying `targetState=LOCKED`.

So with `autoActuation` off: Home app unlock moves the bolt, boot does not. That
is the configuration the owner wants, and it is also the reason a board with no
NFC reader is now a complete setup.

The remaining milestone 2 work is the awkward cases, not the wiring: two rapid
commands, a command arriving during a poll, the vendor app holding the only
connection, and how an ambiguous motor timeout is shown in the Home app.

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
2. Classic ESP32 or S3 as the supported target. The flash evidence is already
   against 4 MB boards: with Bluetooth on, the image fills upstream's dual-OTA
   partition to within 4.5 KB. Internal-RAM headroom for NimBLE + HomeSpan is
   still unmeasured, but the flash question may decide this on its own.
3. Registration slot policy when all lock user slots are full: report and stop,
   or offer a slot-replacement flow (the protocol's evidence for "no free slot"
   is still unverified).
4. Lock credentials are plain-text NVS unless flash encryption is enabled. A
   lock credential is a longer-lived secret than anything else this project
   stores; enabling flash encryption on the bench boards, or accepting the
   exposure, should be a stated decision rather than a side effect.
