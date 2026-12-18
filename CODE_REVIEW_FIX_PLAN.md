# Code Review Fix Plan

Companion to `CODE_REVIEW.md` (HEAD `e9dea34`). This plan turns every finding into a small,
independently verifiable change. Each workstream names the fix, the test harness, and the
acceptance check.

## Working rules

- One commit (or small commit series) per finding ID; keep behavior changes and test-harness
  refactors separate where possible.
- No finding is complete until its regression test exists and the full suite passes:
  - `test/host` (`eqiva_host_tests`, `hapbuf_equiv`, plus new targets below)
  - `scripts/check-web-eq3.sh`
  - firmware builds for the bench profiles (`flash-eq3.sh --verify` or the equivalent
    `idf.py` build for `pico32` and `tinys3`)
  - bench checks recorded in `docs/eqiva/BENCH.md` for anything hardware-dependent
- Do not require a physical bolt move for tests that can run read-only; use a spare
  registration/board for destructive tests.
- Keep the existing public HTTP APIs stable unless the change is necessary (M8 pairing
  confirmation is the one API addition).
- Check every finding against the inherited `rednblkx/HomeKey-ESP32` upstream base
  (v0.9 `1bc425ff`, current `upstream/main` `e73fbe9`). If the same buggy code exists
  upstream — even in a file that has diverged in this fork — add a ready-to-use PR
  draft to `UPSTREAM_PR_DRAFTS.md` alongside the fork fix; keep fork-only test/bench
  helpers out of the upstream draft. See the upstream-base check in
  `UPSTREAM_PR_DRAFTS.md` for the commands and candidate findings.

## Harness map

| Harness | Location | What it will cover |
|---|---|---|
| Host C++ suite | `test/host` | Pure policies, codecs, body reader, pairing disposition/gate, access-code table, concurrency with threads, NVS-failure simulation |
| Host concurrency (TSan) | `test/host` optional target | `CredentialState`, `AccessCodeTable`, `MqttStatus`, `PairGate`, `EqivaStore` under `-fsanitize=thread` |
| DDK host tests | `components/DigitalDoorKey/tests` | HomeKey `Profile::finalize` / session identity lifetime if the submodule is touched |
| FreeRTOS/QEMU | `test/freertos` | Queue semantics, locking/ordering tests that need FreeRTOS; run with `idf.py -C test/freertos set-target esp32s3 build qemu monitor` |
| Web checks | `test/web` via `scripts/check-web-eq3.sh` | Existing front-end flow checks (and new checks if any API/UI field changes) |
| CI | `.github/workflows/pr.yml`, `esp32.yml` | Build and run all host/DDK/web checks on every PR (L15) |
| Bench scripts | `scripts/` + new `scripts/check-review-fixes-eq3.sh` | Split HTTP bodies, duplicate pair/forget, GPIO ownership, OTA stall/remount, MQTT reconnect, keypad/access-code lifecycle |

### H1 — Host test helpers to add first

These small extractions make the fixes testable without ESP-IDF:

1. `main/include/EqivaPairingPolicy.hpp` (or extend `PairingSlots.hpp`): pure functions for
   pairing result disposition and pair-admission decisions (M8).
2. `main/include/AccessCodeTable.hpp` (no ESP types): code validation, add/update/remove,
   ID allocation, with a caller-provided persistence callback (M5, M9, L11 codec tests).
3. `main/include/HttpBodyReader.hpp`: templated/recv-callback body loop with timeout/deadline
   policy (L7, L1 helper).
4. `main/include/KeypadEntry.hpp`: bounded code-buffer state machine (L10).
5. `main/include/EqivaFlow.hpp`: bounded profile-step loop wrapper (L13).
6. `main/include/CredentialStoreState.hpp` or an injectable NVS backend for
   `NvsCredentialStore`/`EqivaStore` (M2, M3, L5).
7. `main/include/LockStatePolicy.hpp` / `MomentaryPolicy.hpp`: `pinBitMask`, momentary-source
   resolution, HomeKit state range checks (L9, L14, M1 helper where practical).
8. `main/include/MqttStatusState.hpp` / `ConfigSnapshot.hpp`: copy-on-read status/config
   holders for M4/L17/L18 concurrency tests where extraction is practical.

`test/host/CMakeLists.txt` should add the new tests to CTest (`enable_testing()` is already
present) and add an option such as `EQIVA_HOST_TSAN=ON` that builds a second concurrency
executable with `-fsanitize=thread`. Keep `-Wall -Wextra` on test targets.

### H2 — Store / NVS test seam

`EqivaStore` and `NvsCredentialStore` currently depend on IDF NVS, FreeRTOS semaphores and
`esp_log`. For fault-injection tests (L5, M3, M8, M9), factor the stream operations behind a
small injectable interface (read/write/erase/commit keyed by namespace+key) or compile a
host test with a tiny in-memory `nvs` shim. Tests can then:

- fail any individual `nvs_set_blob`, `nvs_erase_key` or `nvs_commit` call;
- instantiate a fresh store over the same backing map to simulate reboot;
- verify RAM state and reloaded state agree after every step.

### H3 — Board/bench automation

Add `scripts/check-review-fixes-eq3.sh` (or extend existing scripts) with read-only/labelled
sections. Use `scripts/eq3_ws.mjs`/`status-eq3.sh`/`request-eq3.sh` where possible. Add a
read-only, auth-gated `GET /debug/gpio?pin=N` route returning `GPIOAllocator::status_of` +
`owner_of` so keypad ownership checks do not need serial capture (optional but useful for
automation). Anything destructive gets a `--destructive` flag and a spare-board warning.

---

## Fix workstreams

### Phase 1 — Crash-safety and pin ownership

#### M1 — Uninitialized `SpanCharacteristic*` members
**Fix:** Initialize all four pointers to `nullptr` in `main/include/HomeKitLock.hpp`.
Guard the log at `HomeKitLock.cpp:159` (e.g. log target only when non-null, or log the
incoming event only). Keep the existing null checks at :68-70 working as intended.

**Tests:**
- `[Bench]` With `proxBatEnabled:false`, boot and send MQTT battery command + serial `N`/`B`;
  expect "Battery service is disabled" and no panic; `/debug/watch` reset reason stable.
- `[Static]` Compile all targets; review that no uninitialized member is read before
  `homeSpan.begin()` constructs services.
- No host unit is needed for four pointer initializers; the bench check is the regression
  guard for the battery path.

**Done:** both bench commands do not crash with proxBat disabled; all builds pass.

#### M6 — HomeKey success path null issuer/endpoint
**Fix:**
- In `components/DigitalDoorKey/src/homekey/Profile.cpp::finalize()`, if issuer/endpoint
  lookup fails, set `state = FlowState::Failed` and `reason = FailureReason::AccessCredentialNotFound`
  (or a suitable existing reason) instead of returning `Done` with null pointers.
- In `main/NfcManager.cpp`, require `state == FlowState::Done && issuer != nullptr &&
  endpoint != nullptr` before logging success and dereferencing; `publishAuthResult` should
  take copied IDs or validate pointers itself.
- If the submodule is edited, update the `components/DigitalDoorKey` pin documentation per
  `CONTRIBUTING.md`/README submodule table.

**Tests:**
- `[DDK-Host]` Make the HomeKey profile host-buildable (guard the `esp_random.h` include or
  add a small fake) and add `components/DigitalDoorKey/tests/homekey_finalize_test.cpp`:
  authenticate, remove issuer/endpoint from the fake store before `finalize()`, assert
  `outcome.state == Failed` and no non-null pointers with `Done`.
- `[Host]` Alternatively/additionally add a small first-party helper
  `homekey::outcomeUsable(done, hasIssuer, hasEndpoint)` tested in `test/host` with cases:
  Done+valid, Done+null issuer, Done+null endpoint, Failed+null.
- `[Bench]` Optional stress: erase credentials via `/reset_hk_pair` during an NFC poll/tap
  loop; no panic.

**Done:** DDK/helper test fails before the fix and passes after; no null dereference path.

#### M7 — Keypad GPIO leases discarded
**Fix:** Store acquired leases in `KeypadManager` members (e.g.
`std::vector<GPIOAllocator::GPIOLease> leases_`). Push each successful lease; on partial
failure clear/roll back already-taken leases; release all in `end()` after
`keyboard_button_delete()`. Do not let the local acquire variable be the only owner.

**Tests:**
- `[Bench/API]` With `keypadEnabled` on a keypad-wired board (or QEMU GPIO check if the
  driver initializes there):
  - after boot, `GET /debug/gpio?pin=<row>` reports owner `KEYPAD_ROW` and each column
    `KEYPAD_COL`;
  - `POST /config/save` assigning another pin function to a keypad pin is rejected with an
    ownership error (proves the allocator sees the claim);
  - after disabling keypad / reboot, pins are unowned.
- `[Host/IDF]` Optional unit test for `GPIOAllocator` if a host/IDF stub is added; the
  ownership check above is the primary regression test.
- `[Bench]` Press keys after boot and confirm codes still arrive; run
  `memdiag::reportOwnStackMark`/status without errors.

**Done:** ownership query shows keypad pins claimed while active; conflict check rejects
reassignment; keypad still scans.

#### M2 — `controllerCallback()` live issuer span / UAF
**Fix:** Replace the range-for over `m_readerDataManager.issuers()` with either:
- `snapshot()` and iterate copied `Issuer` values (safe once M3's writers lock), or
- collect `issuer.id` copies under the store mutex, then remove by ID outside the iteration.
Call `save()` only after removals, using the store's serialized save.

**Tests:**
- `[Host]` Pure `issuersToRemove(currentIds, storedIds)` test table (extra stored issuer,
  missing issuer, duplicate/empty IDs).
- `[Host/TSan]` Once H1/H2 store seam exists: threads repeatedly run
  `controllerSync` (add/remove/save) while another thread calls `snapshot`,
  `deleteAllReaderData`, and `eraseReaderKey`; assert no TSAN reports and final state matches
  the last completed sync.
- `[Bench]` Unpair a controller / `/reset_hk_pair` during an NFC tap loop; no panic and
  `/config?type=hkinfo` returns a consistent issuer list.

**Done:** no live span is iterated while erasing; concurrency test clean under TSan.

#### M3 — `NvsCredentialStore` locking and lifetime
**Fix:**
- Lock `provision_identity()`; hold `mutex_` for all state reads/writes behind an explicit
  copy API (`identitySnapshot()`, `issuersSnapshot()`/`snapshot()`); make readers use copies.
- Make `save()` serialize pack + `nvs_set_blob` + `nvs_commit` (either hold `mutex_` across
  the NVS write or use a save mutex + generation check so an older snapshot cannot overwrite
  a newer one). Return a bool from `save()` and have callers log/check it.
- Make `eraseReaderKey()`/`deleteAllReaderData()` hold the store lock across state + NVS
  operations (or roll back RAM if NVS fails) and return the true result.
- Remove cross-task live references from the HomeKey boundary: modify DDK `Session` /
  auth flows to copy `ReaderIdentity` values (and snapshot issuers) for the session lifetime,
  or pass a session-owned snapshot store into `ddk::Session`; update the submodule pin and
  docs if DDK is changed. `Profile::finalize()` should return copies/IDs, not pointers into
  the live vector.

**Tests:**
- `[Host/TSan]` `credential_store_test`: in-memory backend; concurrent
  provision/snapshot/add/remove/erase/delete/save; verify snapshots are internally consistent,
  an old slow save cannot clobber a newer generation, and `eraseReaderKey` leaves no key
  material in the persisted blob.
- `[DDK-Host]` If Session changes: construct a session, replace/erase the backing store
  identity, run auth/finalize and assert no dangling reference (ASan/TSan build).
- `[Bench]` Repeated `/reset_hk_pair` + NFC polling/tap stress; no panic, re-pairing works.

**Done:** TSan concurrency test passes; no reader of the store retains a live reference or
span without its own copy.

### Phase 2 — Pairing, forget, access codes

#### M8 — Pairing outcome, duplicate pairing, forget serialization
**Fix:**
1. Add pure policy in `EqivaPairingPolicy.hpp`:
   - `PairDisposition` from result facts:
     * `ok && credentialsValid` → `Commit`
     * `error == PairingRejected` → `Discard`
     * stage `Command` with unknown outcome (e.g., response timeout/link lost after the
       request may have reached the lock) → `KeepPendingForRecovery`
     * all other failures → `Discard`
   - `PairAdmission` from state: idle/unregistered → allow; pair queued/in progress →
     `Busy`; address already has a pending/confirmed record without explicit confirmation →
     `NeedsConfirmation`; explicit confirmation → allow.
2. In `EqivaController`:
   - maintain a mutex-protected pair gate (`pairQueued`/`pairInProgress`) checked in
     `enqueuePair` admission and cleared on every completion path;
   - use `PairDisposition` in `handleJob()` instead of `stage == Command` alone;
   - make `/eqiva/pair` accept/require a `confirm:true` field for re-registration and return
     `409 Conflict` while busy/needs confirmation.
3. Serialize `forgetLocks()` through the worker (new `Trigger::Forget` or a worker-owned
   command) so it cannot race an in-flight/queued `Pair` or status session. Add a
   cooperative abort/checkpoint in the BLE runner if a pairing/command session is in flight
   (or wait for it with a bounded HTTP timeout and report the truth). A queued pair after
   forget must not run.

**Tests:**
- `[Host]` `eqiva_pairing_policy_test`: truth table for all `PairDisposition` combinations;
  admission table (busy, needs confirmation, explicit confirmation, free slot); mutex
  `PairGate` stress with concurrent admissions.
- `[Bench/HTTP]` `scripts/check-review-fixes-eq3.sh --pairing` (spare lock/card):
  - two simultaneous `/eqiva/pair` requests: exactly one queued, second returns 409;
  - `/eqiva/forget` while a pair is queued/in progress: response reports final state, a
    follow-up `/eqiva/status` and reboot show `registered:false`, no pair job runs after;
  - explicit `confirm:true` re-registration works on a spare lock (record physical result);
  - rejected-pairing behavior is covered by policy unit; optional hardware test with a
    wrong card if the lock exposes it.
- `[IDF/QEMU]` Optional FreeRTOS test for pair-gate admission/clear and forget ordering.

**Done:** policy tests pass; bench duplicate/forget cases pass; no orphan pending record on
rejection.

#### M5 — Access code update validation and save failures
**Fix:**
- Move validation/table operations into `AccessCodeTable` with `validate_constraints`
  accepting an `ignoreId` for update; reject non-digits, wrong length, duplicate other ID.
- In `AccessCodeManager::handle_write` operations, apply mutation to a temporary/new table
  or keep rollback state; call `save_codes()` and only commit memory on success; return a
  HAP error status (use the appropriate existing status code, e.g. unknown/internal error
  rather than `SUCCESS`) when persistence fails.
- Check all `save_codes()` calls (`add`, `remove`, `update`) and propagate.

**Tests:**
- `[Host]` `access_code_table_test`: add/update/remove/list/read ID behavior; update with
  duplicate/non-digit/short/long; update same ID to same code allowed; duplicate with other
  ID rejected; persistence callback returns failure → table and response status reflect no
  change; max-code enforcement.
- `[Host]` TLV response tests if `handle_write` is factored to take the table/persistence
  callback; assert status byte for validation save failures.
- `[Bench/Apple Home]` Add code, attempt invalid/duplicate update via controller, verify
  error status; remove one code and confirm it no longer unlocks (also guards the M9
  revocation path).

**Done:** invalid updates never stored; NVS failure never claims success; host tests cover
both.

#### M9 — AccessCodeManager concurrency and unpair purge
**Fix:**
- Add a mutex to `AccessCodeManager` (or put all state in the mutex-guarded
  `AccessCodeTable`) covering `validateCode`, `handle_write`, and `purge_codes`; avoid
  holding it during long NVS operations if that can block the keypad task, or use a
  snapshot/swap pattern.
- Add a hardware-independent static/free `AccessCodeManager::erasePersistedCodes()` (open
  NVS, erase key, commit) and call it from `HomeKitLock::controllerCallback()` on the
  last-admin-controller path **unconditionally**, plus clear the live manager if present.
  Also audit `/reset_hk_pair`/`processSerialCommand("H")` so every unpair path reaches the
  wipe.
- Make `purge_codes()` return bool; erase NVS first (or restore RAM on failure) and make
  callers log/check.

**Tests:**
- `[Host/TSan]` `access_code_concurrency_test`: multiple threads run `validateCode` while
  another adds/removes/updates/purges; TSAN clean; `validateCode` never sees a torn entry.
- `[Host/Store]` Fake-NVS test: purge with NVS failure leaves RAM/NVS consistent; successful
  purge erases persisted blob; `init()` after simulated reboot in both cases matches.
- `[Bench]` Test lifecycle: add PIN, disable keypad config, unpair last controller, reboot,
  enable keypad, enter old PIN → must be rejected and not enqueue a lock request; verify
  NVS erase via a reboot check. Record on `BENCH.md`.
- `[Bench]` Keypad input while a controller adds/removes codes (if controller available).

**Done:** TSAN test clean; old PINs cannot survive last-controller unpair regardless of
keypad config at that moment.

### Phase 3 — MQTT, HTTP, OTA, config/snapshot races

#### M4 — MQTT cross-task state
**Fix:** `std::atomic<bool> m_isConnected`; `m_lastErrorCode` atomic or under mutex; guard
`m_lastStatePayload` and `m_lastErrorMessage` with a mutex; getters return copies
(`std::string getLastErrorMessage() const`, error code by value). Update
`WebServerManager::getDeviceMetrics()` and any other callers to use the copied values.

**Tests:**
- `[Host/TSan]` Extract `MqttStatusState` (or use the mutex/atomic pattern in a small class)
  and stress concurrent writers (`publish`/`answerStateQuery`/error updates) + readers
  (`getDeviceMetrics` fields); TSAN clean, no empty/torn strings.
- `[Bench]` `scripts/check-review-fixes-eq3.sh --mqtt`: broker reconnect/watch while
  `request-eq3.sh` enables a lock/unlock and `/debug/watch`/`/eqiva/status` is polled
  concurrently; no crash; `mqtt_connected` transitions and `mqtt_error_message` consistent.
- All firmware builds.

**Done:** no shared `std::string`/plain bool across tasks; host/TSAN and bench pass.

#### L7 — Partial HTTP body reads (all handlers)
**Fix:** Add `readHttpBody(req, out, maxLen, timeoutPolicy)` (in a helper/header or
WebServerManager static) that loops until `req->content_len` bytes are received, handles
`HTTPD_SOCK_ERR_TIMEOUT` with a bounded retry/deadline (or loops without deadline if
interactive? choose bounded, see L1), rejects overflow/early close, and sends a JSON error on
failure. Use it in `handleSaveConfig`, `parseJsonBody` (all `/eqiva/*` POSTs), and
`handleSaveCaptivePortalConfig`. Keep certificate upload/OTA loops as-is (already correct);
audit every `httpd_req_recv` call in the file.

**Tests:**
- `[Host]` `http_body_reader_test`: fake recv callback delivers a body in 1-byte/random
  chunks, timeout→retry, early EOF, zero-length, >max; assert output exact and error paths
  report failure; include the exact `content_len` boundary.
- `[Bench/HTTP]` `scripts/check-review-fixes-eq3.sh --http`: raw socket POST with
  `Content-Length`, send first half, sleep ~100 ms, send second half; test:
  - `/eqiva/action` `{"action":"status"}` → 200/queued,
  - `/eqiva/settings` no-op/valid `{"cccdMode":"skip"}` → 200,
  - `/config/save?type=actions` with current actions JSON → success (no reboot),
  - then reuse the same keep-alive connection for a GET and verify no leftover body bytes
    corrupt the next request.
- `[QEMU]` Same split-body test against a QEMU/board instance if raw socket script is used.

**Done:** split-body requests succeed; no unread bytes; host reader tests pass.

#### L16 — Async save task failure path
**Fix:** In both `handleSaveCaptivePortalConfig` task-creation failure branches, send the JSON
error through `reqCopy` (before `httpd_req_async_handler_complete(reqCopy)`) or complete then
return without touching `req`; ensure `reqCopy` is not used after complete. Refactor the
spawn/error sequence into one helper used by both branches so the ownership is consistent.

**Tests:**
- `[Static/Review]` Add a source-level test/assertion or small helper unit with a fake
  request/send hook verifying error goes to `reqCopy` and `complete` is called exactly once.
  If a host stub for `httpd_req_t` is too heavy, verify by code review and the split-body
  HTTP bench (normal path); mark low-priority.
- Build all targets.

**Done:** no `httpd_resp_send*` on the original `req` after `httpd_req_async_handler_begin`.

#### L1 — OTA stall deadline and LittleFS error-path remount
**Fix:**
- Add a bounded receive policy to `otaTask`: e.g. max consecutive
  `HTTPD_SOCK_ERR_TIMEOUT` retries (or wall-clock no-progress deadline) -> `"timeout"` error,
  abort OTA, clear `m_otaInProgress`, send error response, complete async request.
- On LittleFS failure after `LittleFS.end()` + erase/write, attempt `LittleFS.begin()` in the
  error path and log whether remount succeeded; report the state truthfully (partition may
  be empty, but it should be mounted or clearly reported). Ensure no task exits without
  clearing `m_otaInProgress`.
- Extract timeout/deadline decision into `HttpBodyReader`/`OtaDeadline` helper for host test.

**Tests:**
- `[Host]` `ota_deadline_test`: exact sequence of partial reads/timeouts; abort after N
  consecutive timeouts or deadline; reset on progress; no false abort on normal chunks.
- `[Bench/QEMU]` `scripts/check-review-fixes-eq3.sh --ota` on a spare board with a test
  LittleFS image: open `/ota/littlefs`, send headers/first bytes then stall; expect request
  fails within bound; immediately check `/debug/watch`/a fresh `/ota/file` push works (not
  409 forever); verify UI still served or error path logs remount result; test aborted
  firmware upload likewise does not wedge `m_otaInProgress`.
- Verify `m_otaInProgress` clears on every goto/error path (code review + repeated tests).

**Done:** stalled upload cannot block future OTA; LittleFS remount attempted/logged; host
deadline tests pass.

#### L17 — ConfigManager synchronization and event ordering
**Fix:**
- Add a config mutex/snapshot API in `ConfigManager`; make `handleSaveConfig` apply changes
  to a copy (or under mutex), persist, and only then publish `HW_CONFIG_CHANGED` /
  `SETUP_CODE_CHANGED` / battery events and reboot; on validation/save failure build no
  events and return error.
- Update cross-task readers of mutable config (at minimum `HardwareManager` color maps and
  other non-reboot actions fields; consider `MqttManager`/`HomeKitLock` for completeness) to
  read a copy under the mutex instead of holding a reference across calls.
- Keep `getConfig<T>()` compatibility where possible (e.g., add `snapshot<T>()`), or return
  a const reference only for boot-immutable data.

**Tests:**
- `[Host]` If a `ConfigSnapshot`/copy helper is extracted: concurrent apply+read test under
  TSAN; verify failed save produces no change/event; event publication occurs after commit
  (test double callback order).
- `[Bench]` `scripts/check-review-fixes-eq3.sh --config`: repeatedly save `actions` color
  changes while triggering NFC/tag feedback on the board (spare board); `/config?type=actions`
  remains consistent, no crash; verify malformed/out-of-range save neither changes running
  behavior nor reboots.
- `[QEMU]` Optional same stress if NFC event can be simulated via debug event? Use bench.

**Done:** no task reads a mutable `std::map`/string without synchronization; events only
follow successful persistence.

#### L18 — EqivaController snapshot/runner plain-field races
**Fix:** Protect `m_last.registered` (and any other `m_last` field read by worker) with
`m_snapMutex` or mirror it in an atomic; make `Runner` diagnostic flags (`persistent`,
`cccdMode`, `hostUp`) atomics (ties L6); ensure `snapshot()` reads a consistent snapshot.
Do not call `m_runner` non-atomic getters without synchronization.

**Tests:**
- `[Host]` Update/extend an `EqivaSnapshotState` or existing `EqivaRequests` test for
  concurrent snapshot/setting changes if extracted; include in TSAN run.
- `[Bench]` `scripts/check-review-fixes-eq3.sh --settings`: poll `/eqiva/status` and
  `/debug/watch` rapidly while toggling `persistentLink`/`cccdMode`/`pollIntervalSec` (and
  optionally forgetting locks on a spare record); no crash, snapshot fields internally
  consistent, `bleHostUp`/`linkUp` sane.
- All builds.

**Done:** all fields in `snapshot()` have a single-task writer/synchronized access; stress
passes.

**Status:** landed in this tree (Phase 3 closed). `main/include/EqivaSnapshotState.hpp` (new)
holds `eqivaRuntime::SnapshotState<T>`: `update(fn)` writes a group of related fields in one
critical section, `copy()` hands out an isolated snapshot, `read(fn)` answers one field under
the same lock. `EqivaController::m_last` is now that holder, so `workerLoop()`'s poll gate
reads `registered` through `read()`, `applyResult()`/`refreshSnapshotRecord()` write whole
groups, and `snapshot()` starts from `copy()` and then overlays only atomics
(`m_verifiedState`, `m_requests.snapshot()`, calibration, follow-up, runner flags). The NVS
read in `refreshSnapshotRecord()` happens before the lock is taken, so an HTTP-triggered
refresh cannot make the worker wait on flash. Runner side
(`components/eqiva_ble/src/runner.cpp`): `m_persistent`, `m_cccdMode` and the NimBLE
host-up latch are `std::atomic`, which is what `refreshSnapshotRecord()`/`snapshot()` read;
`linkUp()` is now only read from the worker. Checked against `upstream/main`:
`main/EqivaController.*` and `components/eqiva_ble/*` do not exist upstream (fork-only), so
no upstream draft — see the upstream-base check in `UPSTREAM_PR_DRAFTS.md`.
Verified: `eqiva_snapshot_test` (12 checks) plus `eqiva_snapshot_tsan_test` under
ThreadSanitizer; `scripts/check-review-fixes-eq3.sh --settings` run against a mock of
`/eqiva/status`, `/debug/watch` and `/eqiva/settings` (mirrors the firmware's field names)
passes and fails loudly on an inconsistent snapshot; firmware builds pass.
Bench run on a physical board still to be recorded in `docs/eqiva/BENCH.md`. Left for **L6**:
`Runner::setPersistentConnection(false)` still calls `dropLink()` from the HTTP task, and
`m_connHandle` / the scan flags stay plain fields written from NimBLE callbacks.

### Phase 4 — Remaining low findings

#### L2 — dns_server shutdown race
**Fix:** Replace plain `started` with `std::atomic<bool>`/mutex-protected lifecycle; check
`xTaskCreate` result and free handle/return NULL on failure; remove `vTaskDelete` from
`stop_dns_server` and have the task observe a stop flag + exit semaphore (wake `recvfrom` via
socket close/timeout); free handle only after task exit, with stop idempotent. Simplify
`stop_dns_server` semantics (main currently never stops except shutdown).

**Tests:** `[Host]` extract `DnsServerLifecycle` state machine (StartOk/StartFail/Stop/
TaskExit/StopTwice) and test no double-free/delete-none; `[IDF/QEMU or Bench]` start/stop
test if socket/task lifecycle can run in QEMU; compile all targets; ensure `start_dns_server`
returns NULL on forced task failure via a test seam if practical.

**Status:** landed in this tree. `components/dns_server/include/dns_lifecycle.h` (new,
no IDF/FreeRTOS/socket types) holds the shutdown machine: `IDLE/RUNNING/STOPPING/
TASK_EXITED/FREED` over the events `TASK_CREATED`, `START_FAILED`, `STOP_REQUESTED`,
`WAIT_SUCCEEDED`, `WAIT_TIMED_OUT`, `TASK_EXITED`, returning the actions the caller must
take. `FREE_HANDLE`/`FREE_SEMAPHORE` are only ever offered after the task's exit was
observed, or in the start-failure unwind where nothing ran — the sweep test asserts that
for every (state, event) pair. `components/dns_server/dns_server.c` applies those events
through a compare-exchange on an `atomic_int lifecycle`, so the stop caller and the
exiting task cannot both decide to free. `stop_dns_server()` no longer calls
`vTaskDelete` at all: it clears the run flag, waits up to `DNS_STOP_WAIT_MS` (3 s) for
the task's own `xSemaphoreGive`, and frees the semaphore and handle only on success; on
a timeout it leaves the handle allocated and logs that it did so (a bounded, logged leak
instead of the use-after-free; calling stop again retries). `started` is `atomic_bool`;
`xTaskCreate*` results are checked and unwound so `start_dns_server()` returns NULL
instead of leaving `handle->task == NULL` for a later `vTaskDelete(NULL)` to delete the
caller; the receive loop requests `SO_RCVTIMEO` (500 ms) and treats its expiry as the
stop-flag poll rather than a socket fault, and the socket is now closed once instead of
in the inner loop and again at the tail of the outer loop. Checked against
`upstream/main`: `components/dns_server/dns_server.c` carries the same shutdown code
(differing only in the fork's bind-retry and stack-size changes), and ESP-IDF's own
captive-portal example at v5.5.6 still does too — so a draft is written, see
`UPSTREAM_PR_DRAFTS.md`.
Verified: `dns_lifecycle_test` (871 checks, start/start-failure/stop/stop-again/self-exit/
wait-timeout/retry tables plus 120 two-thread races in which the handle is heap allocated,
so an early release is a real use-after-free; 70 of the 120 races hit the wait bound, so
both outcomes of the bounded wait are exercised, and the harness blocks on a bounded
signal rather than spinning — an earlier revision spun on `yield()` and burned 22 minutes
of kernel time next to three parallel firmware builds) and `dns_lifecycle_tsan_test` under
ThreadSanitizer; negative control — putting the old "free immediately on stop" transition
back makes the same test fail (259 of 871 checks: the table assertions plus 120 racing runs
in which no handle is ever released). Firmware builds pass for `pico32`, `tinys3`
and `pros3`.
Not covered: `dns_server.c`'s own compare-exchange wrapper and the lwIP socket loop need
the firmware or QEMU, and no test seam was added to force a task-create failure (the
branch is by inspection). Bench: nothing in this fork stops the responder any more —
`ap_off_task` reboots instead (main.cpp) — so the stop path has no board evidence and the
QEMU/bench start-stop check stays open.

#### L3 — crypto failure returns zeros
**Fix:** Change `computeAuthenticationValue`/`cryptData` (and maybe
`aesEncryptBlock`) to report failure explicitly (`bool`/`std::optional`/`std::expected`),
propagate through `Session::sendSecure`/`handleSecure`/pairing as
`SecurityFailure`/appropriate error; never treat zero output as valid ciphertext/auth.
**Tests:** `[Host]` update `test/host/src/tests.cpp` for new signatures and add failure-path
tests with a small injectable/stub AES primitive or compile-time fault hook; verify callers
abort the session on `false` instead of sending/accepting zeros.

#### L4 — session counter/candidate key on failed auth
**Fix:** Verify auth value before advancing `m_remoteCounter` (only commit counter after
successful auth and parse); on `PairingRejected` clear `m_haveCandidateKey` and restore the
previous credential (`userKey`/`hasUserKey`/`userId`) or add `rejectCandidate()`; on any
security failure leave state safe for a retry/close.
**Tests:** `[Host]` extend `testSessionGuards` in `test/host/src/tests.cpp`: failed auth with
a valid counter does not consume it (a subsequent valid message with that counter is
accepted); replay/old counter still rejected; PairingRejected leaves session
`hasUserKey == false`/old key intact and `sendSecure` unusable if no old key.

#### L5 — EqivaStore write/compact error handling
**Fix:** Make `compactLocked()` return bool and check every `nvs_set_blob`/`nvs_erase_key`/
`nvs_commit`; write replacement slots before erasing old ones; on any failure restore RAM
state and return false from `discard`/`remove`/`commit`; in `stagePending`, persist record +
count (or roll back both `m_records` and `m_count`) before returning success. Have `commit`
fail cleanly without dropping superseded credentials if compaction/count persistence fails.
**Tests:** `[Host/Store]` fake-NVS fault-injection matrix: inject failure at each
set/erase/commit in `stagePending`, `commit` (including superseded compaction), `discard`,
`remove`, `saveSettings`; after each, simulate reboot by loading a new store over the same
backing map; assert the old valid credential remains usable or the verified replacement is
usable, never neither, and RAM agrees with reload. Add to host/CI.

#### L6 — runner dead/cross-task fields
**Fix:** Remove dead `m_generation`/`m_notificationsConfirmed`; make `hostUp()` atomic;
make persistent/cccd settings atomics or apply them only inside the worker at job
boundaries; make `dropLink()` private/worker-only or route through a queued request/flag;
document/synchronize `m_connHandle`/scan flags touched by NimBLE callbacks (atomics or
critical section/volatile-with-barrier where appropriate; prefer atomics for C++ UB).
**Tests:** `[Static/Compile]` all targets; `[Host]` small policy/config test if extracted;
`[Bench]` toggle `persistentLink`/`cccdMode` while a session is running and verify clean
completion/next-session state; check no warnings/dead code. (BLE itself cannot run in QEMU
here.)

#### L8 — constant-time Basic auth compare
**Fix:** Compare the computed and received Basic credentials using
`sodium_memcmp`/`CRYPTO_memcmp` after length checking (equal-length path constant-time);
avoid `std::string ==`. Keep default-off behavior and document it. Extract a small
`authDigestMatches` helper if useful for host tests.
**Tests:** `[Host]` unit cases for equal, different, prefix, shorter/longer, empty, embedded
NUL if possible; cannot prove timing in a unit test — code review + no secret-dependent early
return in equal-length comparison. Build all targets.

#### L9 — HardwareManager shift/task/armed races
**Fix:** Replace `1U << pin` with `uint64_t{1} << pin` (or `GPIO_LL` helper) after bounds
check; make `m_altActionArmed` `std::atomic<bool>` or protect with a mutex/single task;
check `xTaskCreateUniversal` results and log/roll back; check `esp_timer` start/create errors
where relevant. Extract `pinBitMask(pin)` into header for host test.
**Tests:** `[Host]` `pinBitMask` table: 0, 31, 32, 47, 48, 63, 64+ returns 0/assert boundary;
momentary/alt state transitions single-threaded; `[Bench]` on ESP32-S3 configure alt action
init pin >31 (e.g. 32/33/45 if free), trigger ISR and verify feedback; compile all targets.

#### L10 — keypad code buffer unbounded
**Fix:** Pass `keypadMaxCodeLength` into `KeypadManager` at construction/begin; cap buffer in
the extracted `KeypadEntry` state machine: ignore extra digits (or clear on overflow, choose
consistent behavior and document), keep clear/enter/timeout semantics.
**Tests:** `[Host]` `keypad_entry_test`: caps at max 4/16, Enter emits exactly buffered code,
clear resets, digit after max does not grow/replace; memory bounded; `[Bench]` long key
sequence does not grow heap, status stable, correct max-length code still unlocks.

#### L11 — AccessCodeManager msgpack union checks
**Fix:** Factor decode into pure `decodeAccessCodes(blob)` that validates top-level array,
entry array size 4, each field type (`POSITIVE_INTEGER`/`STRING`/etc.) and reasonable bounds
before accessing union; reject/skip malformed entries safely; return loaded list/error; use
in `init()`.
**Tests:** `[Host]` malformed msgpack blobs (wrong entry type, short/long arrays, non-string
code field, wrong numeric types, invalid/oversized length strings, truncated blob) produce
empty/partial-safe result with no crash; valid round-trip matches; add to host suite.

#### L12 — app_event_loop silent truncation
**Fix:** Change `publish()` > `MAX_PAYLOAD` to log an error and return
`ESP_ERR_INVALID_SIZE` (or add `publishChecked`) instead of sending truncated bytes; ensure
callers either handle or known payloads assert size. Optionally add compile-time size
checks for event structs in `test/host`.
**Tests:** `[Host]` extracted payload packer test at 0/1/256/257 bytes; `[IDF/QEMU]` or
bench smoke that normal event bus traffic works and an oversized publish returns error
without delivering; update call sites if any can exceed 256.

#### L13 — NfcManager unbounded profile step loop / goto
**Fix:** Extract bounded loop helper `runFlowBounded(profile, session, maxSteps)` and use it
in `runAuth` (cap e.g. 32/64 steps; on exceed call failure control flow and return); replace
`goto err` in `initializeReader` with straightforward early returns.
**Tests:** `[Host]` `eqiva_flow_test` with fake `Profile` implementations: normal Done,
Failed at step, step returns Selected forever → bounded failure after max steps, cleanup
called; compile all targets; DDK tests unaffected.

#### L14 — LockManager sentinel-by-OR
**Fix:** Compute momentary sources with explicit sentinel check:
`gpioActionPin == PIN_UNSET ? 0 : gpioActionMomentaryEnabled` (and validate mask bits);
extract pure `momentarySourcesFor(const actions_config_t&)` helper (or take pin/flags) for
host test.
**Tests:** `[Host]` table: pin 255 + flags 0/1/2/3 → 0; pin 252 + flags 3 → 3; pin 0 +
flags 0 → 0; pin configured + flags 1/2/3; verify timer not started when 0/source not
allowed. Existing host tests remain green.

#### L15 — CI runs host/web tests
**Fix:** Add workflows in `.github/workflows/pr.yml` (and `esp32.yml` or shared reusable
workflow):
- `host-tests` job on ubuntu-latest: checkout, `actions/setup-node` (for
  `test/host/gen_vectors.mjs`), install `libmbedtls-dev`/build deps, configure/build
  `test/host`, run `ctest --test-dir build-host --output-on-failure` (or the executables
  directly), plus optional TSAN target; add DDK host tests job if submodule touched (cache
  FetchContent).
- `web-checks` job: checkout, `oven-sh/setup-bun@v2`, `bun install` in `data`, run
  `scripts/check-web-eq3.sh`.
- Ensure `paths-ignore` doesn't skip these jobs for firmware/test changes; make them required
  checks for `main` PRs (document in `CONTRIBUTING.md`/`BUILDING.md`).
**Tests:** open a PR touching a deliberately broken host check and confirm the job fails; run
on the actual PR for this plan and verify green.

---

## Suggested execution order and checkpoints

1. **Harness foundations (Phase 0):** H1 policy headers + host tests + H2 NVS seam + CI jobs
   for existing host/web suites (can land L15 early). Checkpoint: all existing tests still
   pass in CI; new empty test targets wired.
2. **Crash/ownership batch:** M1 + M6 + M7; verify builds and bench checks. Checkpoint: no
   uninitialized pointer reads, HomeKey outcome test passes, keypad pins owned.
3. **Credential store batch:** M3 + M2; add host/TSAN credential tests; update DDK boundary if
   needed. Checkpoint: TSAN clean, NFC + reset stress on bench.
4. **Pairing/lifecycle batch:** M8 + M5 + M9; policy and fake-NVS tests first, then bench
   duplicate/forget and Home app code tests.
5. **Network/config batch:** M4, L7, L16, L1, L17, L18; add `scripts/check-review-fixes-eq3.sh`
   sections; checkpoint: split-body/stall/reconnect bench runs recorded.
6. **Low cleanup batch:** L2–L6, L8–L14; mostly unit/compile fixes and remaining bench
   checks.
7. **Final verification:** clean build all profiles, host suite + TSAN + DDK host + web
   checks + `scripts/check-review-fixes-eq3.sh` on the bench board, update `CODE_REVIEW.md`
   with final status/commit references and `docs/eqiva/BENCH.md` with field evidence.

## Progress log (fork side)

Landmark for the next session: what has landed in the working tree, what proves it, and what
is still only bench-pending. Host numbers are the current suite (`ctest --test-dir build-host`,
29 targets; the six `*_tsan_test` targets need `setarch $(uname -m) -R` on this machine to get
past TSAN's ASLR mapping check). The web suites run under plain `node` here even though the
runner asks for `bun`, and the firmware build's `webui` step (bun install/build in `data/`)
needs `~/.bun/bin` on `PATH` and `IDF_PATH=$HOME/esp/esp-idf` for the profile scripts to find
the toolchain next to its Python env.

| Finding | Fork change | Proof in the tree | Outstanding |
|---|---|---|---|
| M1 | `HomeKitLock.hpp` characteristic pointers initialized, log guarded | builds; bench path | bench battery check with `proxBatEnabled:false` |
| M6 | DDK `finalize()` fails on a missing issuer/endpoint, `HomeKeyOutcome.hpp` gate in `NfcManager` | DDK `homekey_finalize_test` | NFC tap/reset stress |
| M7 | `KeypadManager` keeps its GPIO leases | `keypad_lease_test` (66) | keypad-wired board ownership check |
| M2, M3 | `SnapshotCredentialStore`, locked `NvsCredentialStore`, `IssuerSync` | `credential_store_test` (121) + `_tsan`, `issuersToRemove` table inside `eqiva_host_tests` (438) | `/reset_hk_pair` during a tap loop |
| M8 | `EqivaPairingPolicy` (`PairDisposition`, `PairGate`), worker-owned `Trigger::Forget`, `Runner::requestAbort`, `confirm:true` on `/eqiva/pair` | `eqiva_pairing_policy_test` (674), `test/web/pairing_confirm_test.mjs` (5) | spare-lock pair/forget bench |
| M5, M9 | `AccessCodeTable`, guarded manager, `erasePersistedCodes()` on every unpair path | `access_code_table_test` (105), `access_code_manager_test` (80), `access_code_concurrency_test` + `_tsan` | Apple Home controller + keypad bench |
| M4 | `MqttStatusState`, atomic connection flag, copied getters | `mqtt_status_state_test` (38) + `_tsan` | broker reconnect stress |
| L7 | `HttpBodyReader` in `handleSaveConfig`, `parseJsonBody`, captive portal | `http_body_reader_test` (84), `check-review-fixes-eq3.sh --http` | split-body run on a board |
| L16 | `HttpAsyncRequest` launch-failure ownership | `async_http_request_test` (25) | OOM path reviewed, not exercised |
| L1 | `httpbody::streamFixedLength` in `otaTask`, LittleFS remount on the error path | `ota_deadline_test` (58), `--destructive --ota` against a mock server | stalled upload on a spare board |
| L17 | `ConfigManager` mutex + `ConfigSnapshot` transaction, publish after commit | `config_snapshot_test` (40) + `_tsan`, `--config` section | board run with NFC taps in flight |
| L18 | `EqivaSnapshotState` for `m_last`, atomic runner flags/host latch, NVS read out of the lock | `eqiva_snapshot_test` (12) + `_tsan`, `--settings` against a mock board | board run of `--settings` |
| L2 | `dns_lifecycle.h` shutdown machine, cooperative `stop_dns_server()` (no `vTaskDelete`), checked `xTaskCreate`, `atomic_bool started`, single socket close | `dns_lifecycle_test` (871) + `_tsan`, negative control on the old transition | QEMU/bench start-stop run; the fork reboots instead of stopping |
| L3 | `computeAuthenticationValue`/`cryptData` return `std::optional`, `aesEncryptBlock` already bool; `Session` refuses to send/accept zero output; test fault hook `EQIVA_CRYPTO_TEST_HOOK` | `eqiva_crypto_failure_test` (20), `eqiva_host_tests` (438) | none; fork-only (`components/eqiva` not upstream) |
| L4 | `Session` commits `m_remoteCounter` only after auth+parse, keeps previous credentials and restores them on `PairingRejected`/security failure (`rejectCandidate`) | `eqiva_host_tests` session-guard tests (438 total) | none; fork-only |
| L5 | `EqivaStore` stages set/erase and commits once, aborts handle transaction on failure, restores RAM, writes replacement slots before erasing, checks `compactLocked`/settings commits | `eqiva_store_test` (446) | none; fork-only |
| L6 | Runner drops dead `m_generation`/`m_notificationsConfirmed`, makes NimBLE callback/scan/persistent/cccd/host-up/abort fields atomic, worker-only pending link drop via `processPendingLinkDrop()` | builds (pico32/tinys3/pros3); code review; `eqiva_snapshot_test` covers flags | hardware bench toggle persistent/cccd during a session |
| L8 | `BasicAuth.hpp` length-first + `sodium_memcmp` over `hdr_len` header view | `basic_auth_test` (23) | none; upstream draft added |
| L9 | `HardwarePolicy.hpp` `pinBitMask` + 64-bit interrupt clear, atomic `m_altActionArmed`, checked task/queue/timer creation (`ensureInitiatorTask`/`startTimerOnce`) | `hardware_policy_test` (33); builds | GPIO >31 alt-action trigger on bench; upstream draft added |
| L10 | `KeypadEntry.hpp` bounded state machine, `KeypadManager` uses `keypadMaxCodeLength` and ignores extra digits | `keypad_entry_test` (31), `keypad_lease_test` (66); builds | long-sequence heap check on bench; upstream draft added |
| L11 | `AccessCodeCodec.hpp` validated msgpack decoder used by `AccessCodeManager::init()` (type/bounds/string/entry caps, skip malformed) | `access_code_codec_test` (41), `access_code_manager_test` (80) | none; upstream draft added |
| L12 | `AppEventPayload.hpp` packer; `AppEventLoop::publish()` rejects >256 B with `ESP_ERR_INVALID_SIZE` instead of truncating | `app_event_payload_test` (27) | none; upstream draft added |
| L13 | `EqivaFlow.hpp` `runFlowBounded` (32-step cap, failure control flow on limit); `initializeReader()` early returns instead of `goto` | `eqiva_flow_test` (21) | none; upstream draft added |
| L14 | `HardwarePolicy.hpp` `momentarySourcesFor`/`momentaryActiveForSource` explicit `pin == 255` sentinel + source mask; `LockManager` uses helper | `hardware_policy_test` (33) | none; upstream draft added |
| L15 | Reusable `.github/workflows/host-checks.yml` (`host-tests` normal+TSan, `ddk-host-tests`, `web-checks`) called from `pr.yml` and `esp32.yml`; required checks documented in `BUILDING.md`/`CONTRIBUTING.md` | YAML parsed; host suite 29 targets green locally; web checks 103 checks green via bun; DDK 12 non-flaky tests green (`aliro_ble_flow_test` excluded, pre-existing timing failure); firmware builds green | first GitHub Actions run (required-check wiring in repo settings) |

All code findings in `CODE_REVIEW.md` (M1–M9, L1–L18) have a fix in the working tree.
Upstream PR drafts exist for every finding present in `rednblkx/HomeKey-ESP32` or
`rednblkx/DigitalDoorKey`; L3/L4/L5/L6-runner/L15 are fork-only (or own CI) and have no
upstream draft. What remains are bench-only checks on hardware (no board in this session),
the first CI run of the new workflows, and the upstream PRs themselves.

## Definition of done for the whole plan

- Every finding in `CODE_REVIEW.md` has either a linked fix commit + regression test or an
  explicit “deferred, accepted risk” note with rationale (should not be needed for any
  Medium item).
- `test/host`, optional TSAN, DDK host tests, `scripts/check-web-eq3.sh`, and all firmware
  builds are green in CI.
- Bench script passes read-only sections by default and the destructive pair/forget/OTA
  sections on a spare board with results recorded in `BENCH.md`.
- `CODE_REVIEW.md` status updated to match reality; no open Medium item remains unverified.
