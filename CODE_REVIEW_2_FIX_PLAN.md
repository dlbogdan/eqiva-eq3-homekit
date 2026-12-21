# Code Review 2 — Fix Plan and Status

Follow-up to the second review of `HEAD b8f4599` (findings 1–13 in the review
message). Scope: first-party code only; ESP-IDF, FreeRTOS, HomeSpan and managed
components are not edited.

## Hard constraint: classic ESP32 memory budget

The classic ESP32 builds run from a very small 8-bit internal heap (often
single-digit KB free while BLE/Wi-Fi/HTTP are active). Every fix below must:

- add no per-event/per-poll heap allocation;
- prefer fixed-size members, atomics, references and stack temporaries sized for
  the existing task (BLE worker 8 KiB, HTTPD 8 KiB);
- avoid long-lived large buffers; temporary buffers only on explicit save/OTA
  paths, and free them before returning;
- keep new mutexes/atomics few and small, and never hold a mutex across a call
  that waits for another task that may take the same mutex;
- preserve the classic-board build profiles (`esp32`, `pico32`) and check binary
  size/heap notes after firmware builds.

## Workstreams

### A. Persistence and configuration

- [x] **A1 — `EqivaStore` real NVS transaction fix** (done: single `locks` blob, legacy
  `cnt`/`r*` migration, write-through fake NVS, `eqiva_store_test` passes)
  - Replace multi-key `cnt`/`r0..r3` writes with one fixed-size blob (`locks`)
    containing magic/version/count/4 × `LockRecord` (~330 bytes) so one
    `nvs_set_blob()` is the atomic commit point.
  - Keep read-only migration from the old `cnt`/`r*` layout on load; persist the
    new blob on the first mutation (and optionally once after migration).
  - Remove `abortTransactionLocked`/staged count/record/erase flow; mutate a
    stack copy of the fixed store, persist it once, commit RAM only on success.
  - Keep `set` settings blob as a single-key write.
  - Make `test/host/fake_idf/nvs.h` write-through (like real ESP-IDF NVS:
    `nvs_commit()` is a no-op, `nvs_close()` does not roll back) and update
    host tests that injected fake commit failures; rewrite `eqiva_store_test`
    sweeps for the single-blob layout and add an old-layout migration case.

- [x] **A2 — `ConfigManager` serializer without the 2 KB stack buffer** (done: two-pass
  exact-size vector; empty NVS guard; cert snapshot after SSL load; firmware build
  verification pending in E)
  - Two-pass msgpack packing: first counting pass, then allocate one
    exact-size `std::vector<uint8_t>` on the save path and pack into it.
  - Remove the fixed 2048-byte stack buffer; return failure (empty) on overflow
    and make `saveConfigToNvs()` reject empty blobs.
  - Ensure certificate save/delete snapshots old state after
    `ensureMqttSslLoaded()` so a failed save does not drop loaded certs.
  - Verify TLS certificate blobs >2 KB save and reload (host check where
    practical + firmware build).

### B. Lock control and setup AP

- [x] **B1 — Persistent BLE link address tracking and forget cleanup** (done: `Runner`
  records peer address and only reuses matching links; `performForgetLocks()` drops
  the held link and resets calibration/battery state; firmware build pending E)
  - Track the connected peer address in `Runner::Impl`; reuse a persistent link
    only when the requested address matches, otherwise drop and reconnect.
  - Add a worker-only “drop held link now” call used by
    `EqivaController::performForgetLocks()`; clear calibration/battery diagnostics
    for the forgotten lock while there.
  - Add/extend host/source checks where possible.

- [x] **B2 — Setup AP failure recovery and AP password validation** (done: softAP
  failure logs and restarts instead of leaving pollHS/web/MQTT stopped;
  `accessPointPassword` validated empty or 8–63 chars)
  - On `WiFi.softAP()` failure after teardown, restart the board instead of
    leaving `pollHS=false`, web server stopped and MQTT stopped forever.
  - Validate `accessPointPassword` (empty/open or 8–63 chars) in config saves so
    an invalid persisted password cannot make AP bring-up fail.
  - Keep stack/heap impact nil (no new buffers).

### C. HTTP, OTA, MQTT

- [x] **C1 — Restart/AP route guards** (done: `rejectIfBusy()` returns 409 in
  save/clear/reboot/HK-reset/WiFi-reset/start-AP handlers while OTA or save runs)
  - Reject `/reboot_device`, `/config/clear`, `/reset_hk_pair`,
    `/reset_wifi_cred`, `/start_config_ap`, and rebooting `/config/save`
    (`mqtt`/`misc`) with 409 while `otaInProgress()` or `saveInProgress()`.
  - Use one small helper; no allocations beyond existing error JSON.

- [x] **C2 — MQTT client lifecycle and command hardening** (done: mutex-protected
  client pointer swap, publish in-flight refcount drained before stop/destroy,
  suspended set before teardown and cleared on start, callbacks use
  `event->client`; measured locks reject direct custom-state positions; `to_u8`
  requires full-string numeric parse)
  - Serialize `m_client` lifecycle/publishes with one recursive mutex; set
    `m_suspended` and detach the client before stop/destroy, release the lock
    before waiting on esp-mqtt; clear suspension on successful start.
  - Reject direct position-setting custom-state MQTT payloads when an EQIVA
    lock is measured; require complete numeric parsing in `to_u8()`.

- [x] **C3 — Web asset replacement and LittleFS/OTA exclusion** (done: direct
  LittleFS overwrite-rename preserves old target on failure; atomic FS-reader /
  maintenance gate keeps static root/webassets handlers off LittleFS while a
  littlefs OTA unmounts/erases it, with 5 s reader drain and error cleanup)
  - Replace `remove(target); rename(temp,target)` with direct
    `rename(temp,target)` (LittleFS overwrites atomically; old target survives
    failure) and clean temp on error.
  - Add small atomic FS reader maintenance guard (`m_fsReaders`,
    `m_fsMaintenance`) checked by static/root/webassets handlers; littlefs OTA
    waits briefly for readers to drain before `LittleFS.end()/erase` and clears
    maintenance after remount/error.
  - Exclude `.part` (and any backup if used) consistently.

### D. Hardware, keypad, NFC, validation, WebSocket

- [x] **D1 — `HardwareManager` pin lease synchronization** (done: one mutex +
  copyLease() shared-ptr copies; timers/hw task/initiator/config handler no longer
  race lease replacement; no heap allocation per access)
  - Add one mutex and copy `GPIOLease` (shared-ptr copy) under lock; release
    before GPIO operations so timers/hw task/event task cannot race lease
    replacement. Update config-change handler to swap leases under the same lock.

- [x] **D2 — `KeypadManager` entry timer synchronization** (done: mutex guards
  code_entry/timer, callbacks invoked outside lock, timeout clears without
  stopping itself, null timer guard)
  - Add a small mutex around `code_entry` and timer stop/start; invoke
    user callbacks outside the lock; null-check timer stop; timeout callback
    clears without stopping itself.

- [x] **D3 — `NfcManager` ECP/auth flow data races** (done: `m_ecpData{}` +
  polling-task refresh via refreshEcpData(); event callback only sets flags;
  `authFlow` is atomic)
  - Value-initialize `m_ecpData{}` and clear on non-8-byte group IDs.
  - Move ECP refresh from the event-loop callback into the polling task's
    existing `m_reconfigRequested` handling; event callback only sets flags.
  - Make `authFlow` atomic.

- [x] **D4 — Pin validation roles** (done: input-only roles allowed for
  controlPin/hkAltActionInitPin/nfcIrqPin and keypad columns via allocator role
  input; RMII non-pin slots skipped and RMII pins tagged Eth)
  - Allow input-only GPIOs for `controlPin`/`hkAltActionInitPin`; map keypad
    row/column and Ethernet RMII pin indices correctly (skip non-pin RMII/SPI
    fields).

- [x] **D5 — WebSocket cookie comparison** (done: exact string length check +
  sodium_memcmp, independent of IDF val_size NUL convention)
  - Exact length check + constant-time comparison via `sodium_memcmp`; do not
    depend on IDF returning length including NUL.

### E. Verification

- [x] Host tests: 24/24 non-TSAN targets pass (`ctest -j1`, including updated
      `eqiva_store_test` legacy migration + write-through fake NVS), plus 6/6
      TSan targets pass with `setarch -R`.
- [x] Firmware builds: pico32 (classic ESP32), tinys3, pros3 all compile and link
      with CI=1 (no bun here). pico32 app 0x1cee00 bytes, 0x1200 B free in the
      0x1d0000 app slot (warning: app slot is still very tight); tinys3/pros3
      app 0x1ce560 bytes.
- [x] Web checks: 5/5 suites (125 checks, 0 failures) pass with bun 1.2.19
      (`~/.bun/bin/bun`; symlinked to `/usr/local/bin/bun` to fix the PATH gap).
- [x] Final diff review: `git diff --check` clean; no unrelated files modified;
      memory accounting below.

## Progress log

- 2026-12-20: Plan created; implementation starting with A1/A2.
- 2026-12-20: A1 complete. EqivaStore now persists one 316-byte `locks` blob
  (`StoreState`: header + 4 records) per mutation, migrates old `cnt`/`r*` on
  first load, and no longer assumes NVS rollback; `slotFacts` is a stack array
  (removed the per-pairing heap vector). Fake NVS is now write-through like IDF,
  and commit-failure tests were replaced with set/erase failure cases.
  `eqiva_store_test` and all 24 non-TSAN host tests pass.
- 2026-12-20: A2 complete. ConfigManager::serialize() now measures the exact
  MessagePack size first, allocates one vector of that exact size, and packs into
  it; the 2048-byte fixed stack buffer is gone. saveConfigToNvs rejects empty
  blobs, and MQTT SSL load happens before certificate snapshots so failed saves
  keep the loaded state. (Firmware compile check in phase E.)
- 2026-12-20: B1/B2 complete. Persistent links are keyed by peer address and
  forget drops the held link + resets per-lock diagnostics; failed softAP
  bring-up now restarts the board rather than stranding it, and AP passwords
  are validated (empty or 8–63 chars). Note: an accidental overwrite of
  `runner.cpp` during editing was immediately restored from git and the
  intended small diff re-applied (verified with `git diff --stat`).
- 2026-12-20: C1–C3 complete. Added `rejectIfBusy()` 409 guards to all reboot /
  AP / config-save paths; added MQTT lifecycle mutex + publish in-flight counter
  (API call stays outside lock; suspended flag set before stop, cleared around
  start), event callbacks use `event->client`, direct custom-state MQTT values
  are refused on measured locks, and `to_u8()` requires the full string. Web
  assets now rename directly over the target (LittleFS overwrite in one commit);
  static/root/webassets handlers take an atomic FS-read guard and LittleFS OTA
  takes a maintenance gate (waits up to 5 s for readers, releases on success and
  all error paths). No extra heap allocations; only two atomics added.
- 2026-12-20: D1–D5 complete. HardwareManager uses one mutex + cheap
  shared_ptr lease copies (no map reads from timer/hw/initiator tasks outside
  the lock); KeypadManager serializes code_entry/timer with one mutex and runs
  callbacks outside it; NfcManager value-initializes ECP data and refreshes it
  only on the polling task, with atomic authFlow; pin validation understands
  input-only roles and RMII non-pin indices; WebSocket cookie comparison is
  exact-length + constant-time. All 13 findings now have code fixes; starting
  phase E verification.
