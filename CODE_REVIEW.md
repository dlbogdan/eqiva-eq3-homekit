# Code Review — eqiva-eq3-homekit

Reviewed 2026-12-17 against HEAD `e9dea34` (first-party code unchanged since `b1c3657`;
the commits between are toolchain/docs/build config plus the previous review).

**Scope:** all first-party code — `main/` (~15.7k lines), `components/eqiva`,
`components/eqiva_ble`, `components/panic_box`, `components/dns_server`, build config
(`sdkconfig.defaults*`, partition CSVs), host tests, CI. Vendored code (HomeSpan/upstream,
msgpack-c, DigitalDoorKey submodule) reviewed only at the interface boundary. The NFC reader
drivers (Pn532/Pn7160/ST25R3916) were reviewed at interface level, not line-by-line.

**Verification:** `test/host` passes (383 checks, 0 failures) and `hapbuf_equiv` passes. The
web suite (`scripts/check-web-eq3.sh`) could not run here because `bun` is not installed.
The Medium findings from the previous revision were re-checked against the current tree and
remain open; several are expanded below, and new findings M6–M9 and L16–L18 were added.

**Fix status (2026-12-17 working tree):** every finding below (M1–M9, L1–L18) now has a
fix and a host/firmware verification in `CODE_REVIEW_FIX_PLAN.md`'s progress log: 29 host
targets green (including six TSan targets), web checks green (103 checks), and `pico32` /
`tinys3` / `pros3` firmware builds green. Upstream PR drafts are ready in
`UPSTREAM_PR_DRAFTS.md` for all findings present in the HomeKey-ESP32 base, DigitalDoorKey,
and the shared DNS component. Remaining open work is bench-only (hardware runs recorded in
`docs/eqiva/BENCH.md`) and opening the upstream PRs.

## Overall assessment

This is unusually high-quality firmware for an ESP32 hobby/prosumer project. The codebase
has a genuine engineering culture: bench-measured constants with dates, rationale comments
that record *why* (including failed attempts), pure decision functions extracted for host
testing, and verified-state discipline around the one thing a lock must never get wrong
(claiming a bolt position nobody measured). I found **no remotely exploitable
vulnerabilities** and no critical defects. The findings below are mostly concurrency
hygiene, one latent UB cluster, credential-store lifetime/locking gaps, and a few robustness
gaps in the optional keypad and pairing paths.

## Strengths (worth preserving)

- **Secrets are masked in every JSON dump** — `serializeToJson` replaces any
  `*Password*`/`*Passwd*` field with `********` (ConfigManager.cpp:1132-1133). No HTTP route
  exposes raw credential values.
- **Every sensitive handler is auth-gated** — all 17 sensitive handlers (config, OTA,
  certificates, coredump, `eqiva/*`) call `basicAuth()`; the captive-portal table
  deliberately omits `/config`, `/certificates`, `/ota/*`.
- **OTA is well-built**: size gated against the partition, single-flight via CAS,
  `esp_ota_end()` validation, and rollback properly confirmed once the web server is serving
  (main.cpp:862-893) with `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`.
- **Security lifecycle hygiene**: last admin controller unpaired → wipe HomeKey data *and*
  purge access codes; measured locks refuse MQTT "state" topics and retained commands
  (MqttManager.cpp:546-581); HAP characteristics range-guarded before `setVal`
  (HomeKitLock.cpp:390-410). (The access-code purge has an initialization gap — see M9.)
- **GPIOAllocator** (header-only, 340 lines) is a proper RAII pin arbiter: roles/consumers,
  shareable LED/bus semantics, per-target restricted/strapping tables including the
  octal-PSRAM S3 variant, claim-ID-based release. (The keypad currently discards its
  leases — see M7.)
- **panic_box + `--wrap`**: order-independent crash capture into RTC memory with
  magic/version validation — and PanicBoxHooks.cpp documents *why* the first attempt (weak
  hook overrides) silently linked nothing.
- **Test vectors from an independent source**: `test/host` checks the protocol layer against
  vectors transcribed from the ISC-licensed keyble reference, "nothing reuses the firmware's
  own reasoning." The suite is 383 checks at this HEAD.
- **`PackedBlob`** sticky-failure flag: "a partial record must never replace a good blob in
  NVS."
- Encrypted build variant is coherent: release-mode flash encryption +
  `CONFIG_NVS_ENCRYPTION` + encrypted `nvs_keys` partition + early NVS-sec registrar that
  beats HomeSpan's static-init `nvs_flash_init()` (NvsSecEarlyInit.cpp).

## Findings

### Medium

**M1 — Uninitialized `SpanCharacteristic*` members dereferenced from event handlers**
`main/include/HomeKitLock.hpp:45-48` — the four raw pointers (`m_lockCurrentState`,
`m_lockTargetState`, `m_statusLowBattery`, `m_batteryLevel`) have **no initializers** and are
indeterminate until service constructors run (HKServices.cpp:114-115, 199-200). Two problem
sites:

- HomeKitLock.cpp:159 dereferences `m_lockTargetState->getVal()` **unconditionally** in the
  `LOCK_STATE_CHANGED` subscriber, which is registered at line 153 — ~85 lines and one slow
  `homeSpan.begin()` before the characteristic exists. Any event in that window is a
  wild-pointer call.
- HomeKitLock.cpp:68-70 *tests* `if (m_statusLowBattery)` / `if (m_batteryLevel)` — testing an
  indeterminate pointer is UB, and when `proxBatEnabled` is false these are **never assigned
  at all**, so a `BTR_PROP_CHANGED` event (e.g. from the MQTT battery command,
  MqttManager.cpp:627-639) reads garbage and may call through it.

*Fix:* `= nullptr` in the header (the existing tests then work as intended) and guard the log
at :159. One-line-class fix for a real landmine.

**M2 — `controllerCallback()` iterates a "snapshot" that is actually a live alias; concurrent erase → use-after-free**
HomeKitLock.cpp:493-514 claims "iterate over a snapshot copy since removeIssuerIfItExists
locks internally" — but `issuers()` returns a `ddk::span` (ReaderDataManager.cpp:221-223;
Span.h:29-130 is a non-owning pointer+size view), copied **without the mutex**. Then:

- `removeIssuerIfExists()` (line 504) erases from the live vector *during* the range-for:
  stale span end, reads of moved/destroyed `Issuer` objects (formally UB; mostly benign today
  because capacity doesn't shrink).
- Concurrently, `deleteAllReaderData()` from the HTTP `/reset_hk_pair` handler
  (WebServerManager.cpp:1535, httpd task) or serial debug command `'D'` (HomeKitLock.cpp:279)
  does `issuers_.clear()` — freeing the buffer the HomeSpan task is iterating → **UAF**.

The same live span problem exists in the HomeKey path: `ddk::homekey::Profile::finalize()`
iterates `session.store().issuers()` and returns raw `Issuer*`/`Endpoint*` into that vector
(see M3/M6).

*Fix:* use the `snapshot()` accessor that exists precisely for this
(ReaderDataManager.hpp:27-32), or copy the issuer IDs under the mutex. Note that `snapshot()`
is only a real fix once M3 is fixed so writers also hold the lock.

**M3 — `NvsCredentialStore` is not actually thread-safe; live references/spans cross tasks**
`main/ReaderDataManager.cpp:211-254`, `main/include/ReaderDataManager.hpp:50-52`,
`main/NfcManager.cpp:129,172,305,466`

The previous revision noted that `reader_identity()` is read cross-thread while writers lock.
The real situation is broader:

- **`provision_identity()` does not take `mutex_` at all** (ReaderDataManager.cpp:215-219),
  yet it reassigns `identity_` during NFC pairing (`HK_HomeKit.cpp:359`). It races every
  reader.
- `reader_identity()` returns a live `const&` and `issuers()` returns a non-owning
  `ddk::span` with no lock. `NfcManager` reads `reader_identity()` from the event-loop task
  and the polling task; `NfcManager.cpp:466` passes `reader_identity().sub_identifier` while
  reading. `NfcManager::buildAuthSession()` creates a `ddk::Session`, whose constructor
  stores a span into `identity_.public_key_x`
  (`components/DigitalDoorKey/src/session/Session.cpp:26`). `eraseReaderKey()` (via
  HKServices.cpp:169 on the HAP task), `provision_identity()`, and `load()` can free that
  storage mid-session → UAF.
- `Profile::finalize()` iterates the live `issuers()` vector and returns pointers into its
  elements; `controllerCallback()` iterates the same vector (M2).
- `save()` packs under the mutex (lines 231-235), then releases it before
  `nvs_set_blob()`/`nvs_commit()` (lines 240-248). Two concurrent saves can interleave and
  write an older snapshot last (e.g., losing a persistent-key update written by the NFC
  polling task while a controller-sync save from the HomeSpan task commits).

*Fix:* make `reader_identity()`/`issuers()` unavailable across task boundaries or return
values copied under the mutex; lock `provision_identity()`; make `save()` either hold the
mutex across snapshot+write+commit or serialize saves with a separate write mutex/queue; audit
DigitalDoorKey consumers so sessions copy credential bytes instead of retaining spans into
the store.

**M4 — MqttManager: unsynchronized `std::string`/`bool` across two tasks**

- `m_lastStatePayload` (MqttManager.hpp:185) is written by `esp_mqtt_task` in
  `answerStateQuery()` (MqttManager.cpp:426) and by the event-loop task in
  `publishLockState()` (:668-669). A broker reconnect coinciding with a bolt move = concurrent
  `std::string` mutation → possible heap corruption.
- `m_lastErrorMessage` (hpp:191) written on the mqtt task (:951); `getLastErrorMessage()`
  hands out a **const reference** (hpp:66) read from web/WS tasks — reader can hold a
  reference to a buffer being reassigned. `m_lastErrorCode` is similarly a plain field read
  from the web task.
- `m_isConnected` (hpp:168) is a plain bool written on the mqtt task (:63, :257, :263, :354)
  — the header already includes `<atomic>` and uses it for `m_publishCount`, so this is an
  oversight.

*Fix:* `std::atomic<bool>` for `m_isConnected`; return error code/message by value under a
mutex (or atomic state code + format-on-read) for the strings.

**M5 — `AccessCodeManager::update_code()` bypasses all validation; persistence failures are ignored**
`main/AccessCodeManager.cpp:294,329,341-374`

`add_code()` runs `validate_constraints()` — length, digits-only, duplicates
(AccessCodeManager.cpp:255-265) — but `update_code()` (:341-374) assigns **any** string at
:358. Via the HomeKit AccessCode control point (HKServices.cpp:231-245), a paired controller
can set a duplicate or non-digit code. Consequence: two entries can hold the same code, so
**removing one leaves the other working** — a revocation that silently doesn't revoke. Also,
`save_codes()` return values are ignored at :294, :329, :360 — the TLV response claims success
even when NVS persistence failed (in-memory and flash diverge until reboot).

*Fix:* run `validate_constraints` in update (excluding self-match), and propagate save failure
into the response status.

**M6 — HomeKey success path can dereference a null issuer/endpoint**
`components/DigitalDoorKey/src/homekey/Profile.cpp:226-256`,
`main/NfcManager.cpp:426-432,463-466`

`Profile::finalize()` sets `outcome.state = FlowState::Done` before looking up the issuer and
endpoint; if the lookup fails it only logs a warning and returns `Done` with both pointers
null (lines 247-250). `NfcManager::runAuth()` tests `if (outcome)` (true for `Done`), and
`publishAuthResult()` treats any state other than `Failed` as success and dereferences
`authResult.issuer->id` and `authResult.endpoint->id` (NfcManager.cpp:430-432).

With the credential-store races in M2/M3 (controller unpair, `/reset_hk_pair`, `NFCAccess`
erase, or `provision_identity` during a tap), the issuer can disappear between
authentication and `finalize()`, turning a race into a null-pointer crash on the NFC task.
Even without the race, the defensive check is missing.

*Fix:* in `Profile::finalize()`, treat a failed issuer/endpoint lookup as `FlowState::Failed`
(or return null only with `Failed`); in `NfcManager::publishAuthResult()`, require
`state == Done && issuer != nullptr && endpoint != nullptr` before logging success.

**M7 — `KeypadManager::begin()` discards every GPIO lease immediately**
`main/KeypadManager.cpp:68-85`

```cpp
for (auto pin : out_gpios) {
    auto lease = GPIOAllocator::instance().acquire(...);
    ...
} // lease destroyed at end of each iteration
```

`GPIOLease` owns the only strong references to `PinControl` and `Claim`. Destroying the
local `lease` at the end of each loop body invokes the claim deleter (removing it from the
allocator) and `~PinControl()` (`gpio_reset_pin()` + entry release) **before**
`keyboard_button_create()` runs. `keyboard_button_create()` later configures the pins
directly, so the keypad may still scan, but every pin is unowned as far as `GPIOAllocator`
is concerned: conflict validation, `owner_of`, settings validation, and future reconfiguration
cannot see the keypad pins, and the reset happens before driver init.

*Fix:* store the leases as members (e.g. `std::vector<std::expected<GPIOLease, ...>>`) for
the lifetime of the keypad, release them in `end()`, and roll back already-acquired pins on a
partial-acquire failure.

**M8 — Rejected pairing retains the pending credential; duplicate pair/forget are not serialized**
`main/EqivaController.cpp:366-392,872-900,944-971`,
`components/eqiva_ble/src/runner.cpp:1290-1305`,
`main/WebServerManager.cpp:4023-4060,4144-4173`

- `drivePairing()` returns `Stage::Command` for both `PairingRejected` and
  `PairingModeExpired`. In `handleJob()`, any non-ok result with `stage == Command` keeps the
  staged pending record (`EqivaController.cpp:379-384`). For an explicit
  **`PairingRejected`** no slot was taken and the record should be discarded; as written the
  board keeps trying an explicitly rejected key on every poll, reports
  `registered/pendingPairing`, and repeated failures for different locks can accumulate
  stale pending records (four slots). Only “outcome unknown after the request possibly
  reached the lock” (e.g. reply timeout) should retain pending.
- `enqueuePair()`/`handleEqivaPair()` do not reject duplicate pairing while one is queued or
  in progress, or when a confirmed lock already exists without an explicit server-side
  confirmation. Two quick submissions can consume two lock user slots; a re-registration
  that fails after the lock accepted leaves an orphan slot on the lock.
- `forgetLocks()` runs on the HTTP task while the worker may be mid-session, and it does not
  cancel a queued `Pair` job. A pair queued before “forget” can execute afterwards and
  re-register the lock; an in-flight pairing can race `remove(0)`/`commit()` and leave the
  store and lock slot inconsistent.

These are the open items PLAN.md 4H already names. *Fix:* discard on
`ErrorCode::PairingRejected`; reject/409 duplicate pair from admission through completion
(with a confirmation token/flag for intentional re-registration); route forget through the
worker queue (or a worker-owned command) so it cannot run concurrently with pair/use.

**M9 — AccessCodeManager is unsynchronized across tasks; unpair wipe is skipped when keypad is disabled**
`main/AccessCodeManager.cpp:133-165`, `main/HomeKitLock.cpp:108-117,468-476`,
`main/HKServices.cpp:231-244`

- `validateCode()` runs on the default event-loop task (from the `KEYPAD_CODE_ENTERED`
  subscriber, HomeKitLock.cpp:114), while `handle_write()`/`purge_codes()` mutate
  `access_codes` from the HomeSpan/serial/HTTP tasks (HKServices.cpp:237). A concurrent
  `remove_code()`/`add_code()`/`purge_codes()` during `validateCode()`'s `std::find_if` is a
  data race and potential iterator-invalidation UAF.
- `HomeKitLock::controllerCallback()` purges access codes only `if (m_accessCodeManager)`
  (HomeKitLock.cpp:473), but `m_accessCodeManager` exists only when `keypadEnabled` was true
  at boot (`initKeypad()` returns at :100-102). If the keypad is disabled when the last admin
  controller is unpaired, the old codes remain in NVS; enabling the keypad later loads them
  (`AccessCodeManager::init()`) and they can still unlock the door. The last-controller wipe
  invariant should not depend on the optional keypad being initialized.
- `purge_codes()` clears `access_codes` before opening/erasing NVS and returns on failure
  (:133-151), so an NVS failure leaves RAM and flash divergent; callers ignore the result.

*Fix:* add a mutex around all `AccessCodeManager` operations (or confine all access to one
task); perform the unpair purge independently of `keypadEnabled`; erase NVS first (or
reload/roll back RAM) and check the result.

### Low–Medium

**L1 — OTA upload can be stalled forever, blocking all future OTA**
`otaTask` loops indefinitely on `HTTPD_SOCK_ERR_TIMEOUT` (WebServerManager.cpp:3440-3444) with
no overall deadline. A client that opens `/ota/*` and stalls without closing keeps
`m_otaInProgress` set → every subsequent upload gets 409 until reboot. With `webAuthEnabled`
off by default, any LAN client can do this. *Fix:* bounded consecutive-timeout count or a
wall-clock cap.
Related: the LITTLEFS OTA error path leaves the spiffs partition **erased and unmounted**
(:3429-3433 erase; error path :3516-3530 never remounts) — web assets are gone until the next
successful littlefs push or reflash. The header (WebServerManager.hpp:103) acknowledges "no
rollback"; at minimum remount-or-log loudly on the error path.

**L2 — dns_server shutdown race**
`stop_dns_server()` (dns_server.c:296-303) does `vTaskDelete(handle->task); free(handle);` —
but the task deletes *itself* at :270, so a stop landing as the task exits deletes a dangling
handle; and if `xTaskCreate` failed (:289-292 unchecked), `handle->task` is NULL →
`vTaskDelete(NULL)` deletes the **caller**. `started` is a plain bool across tasks (:64). Low
impact (called once at shutdown) but cheap to harden.

### Low

- **L3** — `components/eqiva/src/crypto.cpp`: `computeAuthenticationValue`/`cryptData` return
  all-zero vectors when mbedTLS fails; callers can't distinguish failure from a legitimate
  zero value.
- **L4** — `components/eqiva/src/session.cpp`: `m_remoteCounter` is consumed *before* the auth
  check (a failed-auth message burns the counter); on `PairingRejected` the candidate key stays
  in `m_credentials` with `m_haveCandidateKey` true — harmless today (sendSecure gates on
  `hasUserKey`) but inconsistent state.
- **L5** — `main/EqivaStore.cpp`: `compactLocked()` ignores `nvs_set_blob`/`nvs_erase_key`
  returns; memory and NVS can diverge silently on write failure. Also `stagePending()`
  (:280-302) assigns `m_records[slot]` and advances `m_count` **before**
  `writeCountLocked()`/`writeRecordLocked()` succeed, so a failed NVS write returns `false`
  while RAM already holds a usable pending credential for a pairing that was refused — write
  and commit first or roll back both fields on failure.
- **L6** — `components/eqiva_ble/src/runner.cpp`: dead members `m_generation`/
  `m_notificationsConfirmed`; `hostUp()` is a plain bool written from the NimBLE task;
  `m_connHandle`, `m_scanning`, `m_scanMatched`, `m_persistent`, `m_cccdMode` are plain
  cross-task fields; `dropLink()`/`setPersistent()` are public and not held against a running
  job by `m_jobMutex` (mitigated by `linkUp()` re-checks, but they can still tear down an
  in-flight session).
- **L7** — WebServerManager body handlers assume one `httpd_req_recv()` delivers the whole
  body: `handleSaveConfig` (~:1129-1136), `parseJsonBody()` used by all `/eqiva/*` POSTs
  (:3733-3749), and `handleSaveCaptivePortalConfig` (:2345-2360). A body arriving in two TCP
  segments yields "Invalid JSON" (and leaves unread bytes on the connection). Loop until
  `content_len` is consumed (the certificate upload and OTA handlers already do this).
  `handleSaveConfig` also returns `ESP_FAIL` without sending a response if `recv` returns
  `<= 0` (:1131-1133).
- **L8** — Basic-auth digest compare is not constant-time (WebServerManager.cpp:492), and auth
  is entirely off unless `webAuthEnabled` (:466-468). Both are documented LAN-threat-model
  tradeoffs; noted for completeness. The captive portal exposing `/eqiva/*` to AP joiners is
  deliberate and commented (:691-699), backed by BLE proximity + key-card pairing.
- **L9** — HardwareManager.cpp:157, :239: `1U << pin` is UB/wrong-bit for GPIO ≥ 32 (S3 has up
  to 48); use a 64-bit mask or the HAL helper. Also `m_altActionArmed` is a plain bool across
  three tasks (:440, :492, :545), and `xTaskCreateUniversal` results are unchecked (:150,
  :234, :357) — a failed create silently strands the event queue.
- **L10** — KeypadManager.cpp:185: `code_buffer += key` is unbounded; the inactivity timer
  restarts on every press, so continuous entry grows memory indefinitely. Cap at
  `keypadMaxCodeLength` (the manager doesn't currently receive that config value; pass it in
  from `HomeKitLock::initKeypad()`).
- **L11** — AccessCodeManager.cpp:84-87: `init()` reads msgpack union members (`.via.u64`,
  `.via.str`) without per-element type checks; a corrupt NVS blob misreads the union and
  `code.code.assign(f[1].via.str.ptr, ...)` can copy from a non-string union member. Local-only
  vector, but the rest of the file is more defensive.
- **L12** — app_event_loop.cpp:42-46: `publish()` silently **truncates** payloads >256 B (logs
  "truncating", then delivers the truncated bytes → subscriber deserialization fails
  mysteriously). Rejecting would be more honest; today's payloads fit, but it's a landmine for
  any future JSON-ish event.
- **L13** — NfcManager.cpp:459-461: `while (state != Done && state != Failed) state =
  profile.step(...)` has no iteration cap — a non-terminal step in the DDK hangs the poll task
  (watchdog or nothing). Also the `err:` label / `goto` shape at :231-241 reads like a bug
  though it works.
- **L14** — LockManager.cpp:152-155: `(gpioActionMomentaryEnabled | gpioActionPin) == 255`
  treats a configured pin as "unset" whenever `pin | flag == 255` (e.g. pin 252–255 with flag
  bits set). Unreachable with valid GPIO numbers on either target, but sentinel-by-OR
  arithmetic is fragile — prefer `pin == PIN_UNSET`.
- **L15** — **CI never runs the host test suite.** `test/host` (1,064 lines of protocol checks
  against independently-generated vectors) is excellent and hardware-free, but no workflow in
  `.github/workflows/` invokes it — pr.yml builds 4 targets and nothing else. Nor does CI run
  `scripts/check-web-eq3.sh`. A 2-minute `cmake` job (and a bun web-check job) on PRs would
  protect the layers where regressions are cheapest to catch.
- **L16** — In both captive-portal save task-creation failure branches
  (WebServerManager.cpp:2492-2497 and :2525-2530), the code calls
  `httpd_req_async_handler_complete(reqCopy)` and then `sendJsonError(req, ...)` on the
  original request. After async handoff, responses should be sent through `reqCopy` before
  completing it (as the OTA error path does at :3522-3529); the original request is owned by
  the httpd task and the main loop is unblocked by `complete()`. Rare OOM-only path, but the
  ownership is wrong.
- **L17** — `ConfigManager` exposes mutable config by reference and is not synchronized with
  readers. `handleSaveConfig()` mutates the live structures and publishes `HW_CONFIG_CHANGED`
  (WebServerManager.cpp:1190-1230) **before** `updateFromJson()`/`saveConfig()` complete; for
  `actions` saves no reboot is triggered. Other tasks read the same structures concurrently
  (e.g. `HardwareManager::runFeedbackSequence()` copies `neopixelSuccessColor` /
  `neopixelFailureColor` maps while HTTP `updateFromJson<actions_config_t>()` calls
  `clear()`/`emplace()` on them), which is a data race on `std::map`. Apply updates under a
  lock or to a copy, publish change events only after persistence succeeds.
- **L18** — `EqivaController` has small cross-task plain-field reads: `workerLoop()` reads
  `m_last.registered` without `m_snapMutex` while HTTP-triggered setters
  (`setPollInterval`/`setAutoActuation`/`forgetLocks`) call `refreshSnapshotRecord()` under
  that mutex and rewrite `m_last`; `snapshot()`/`refreshSnapshotRecord()` read
  `m_runner.persistentConnection()`/`cccdMode()` (plain `bool`/enum) while HTTP mutates them.
  Move the `m_last.registered` check under the mutex (or cache it in an atomic) and make the
  runner diagnostic flags atomic.

## Security posture summary

| Area | State |
|---|---|
| HTTP auth | Off by default (`webAuthEnabled`); all sensitive handlers gated when on; passwords masked in all JSON output |
| OTA | Size-gated, single-flight, image-validated, rollback-armed + confirmed; stall-DoS gap (L1) |
| Flash/NVS secrets | Plaintext by default; coherent encrypted variant (release flash-enc + NVS enc + nvs_keys) |
| MQTT TLS | CA cert mandatory (configureSSL fails without it); `allowInsecure` skips only the CN check, with a warning log |
| Key material lifecycle | HomeKey data wiped on last-controller-removal; access-code purge skipped when keypad disabled (M9); store accessors/save not thread-safe (M3); pending credential kept after explicit pairing rejection (M8) |
| BLE | Central-only, SM off (app-layer auth), single connection — minimal attack surface |

## Suggested priority order

1. **M1 + M6** — initialize HomeKit characteristic pointers, guard the log :159, and reject
   null issuer/endpoint in HomeKey finalize/publish (crash-safety, small fixes).
2. **M3 + M2** — one coherent locking/snapshot model for `NvsCredentialStore`; stop using live
   references/spans across tasks; use `snapshot()` or copied IDs in `controllerCallback()`.
3. **M7** — retain keypad GPIO leases for the keypad lifetime.
4. **M8** — discard on `PairingRejected`; reject/serialize duplicate pairing and forget against
   the BLE worker.
5. **M9 + M5** — lock `AccessCodeManager`, purge access codes regardless of keypad state,
   validate `update_code`, and propagate persistence failures.
6. **M4** — atomics/mutex for MQTT status members.
7. **L7 + L16** — loop HTTP body reads everywhere; fix async-handler error response ownership.
8. **L15 + L1** — wire `test/host` and web checks into PR CI; OTA stall deadline and littlefs
   error-path remount.
9. The remaining Low batch — mostly one-liners (L9 shift, L10 cap, L12 reject-not-truncate,
   L17 config snapshot, L18 snapshot/atomic reads).

Nothing here blocks merging or shipping; the Medium items are worth a cleanup pass since each
is localized and the most serious ones are small fixes.
