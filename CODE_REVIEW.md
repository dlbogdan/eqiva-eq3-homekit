# Code Review — eqiva-eq3-homekit

Reviewed 2026-12-14 against HEAD `b1c3657` (working tree = IDF 5.5.5→5.5.6 bump only).

**Scope:** all first-party code — `main/` (~15.7k lines), `components/eqiva`,
`components/eqiva_ble`, `components/panic_box`, `components/dns_server`, build config
(`sdkconfig.defaults*`, partition CSVs), host tests, CI. Vendored code (HomeSpan/upstream,
msgpack-c, DigitalDoorKey submodule) reviewed only at the interface boundary. The NFC reader
drivers (Pn532/Pn7160/ST25R3916) were reviewed at interface level, not line-by-line.

## Overall assessment

This is unusually high-quality firmware for an ESP-IDF hobby/prosumer project. The codebase
has a genuine engineering culture: bench-measured constants with dates, rationale comments
that record *why* (including failed attempts), pure decision functions extracted for host
testing, and verified-state discipline around the one thing a lock must never get wrong
(claiming a bolt position nobody measured). I found **no remotely exploitable
vulnerabilities** and no critical defects. The findings below are mostly concurrency hygiene,
one latent UB cluster, and a few robustness gaps.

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
  purge access codes (HomeKitLock.cpp:470-476); measured locks refuse MQTT "state" topics and
  retained commands (MqttManager.cpp:546-581); HAP characteristics range-guarded before
  `setVal` (HomeKitLock.cpp:390-410).
- **GPIOAllocator** (header-only, 340 lines) is a proper RAII pin arbiter: roles/consumers,
  shareable LED/bus semantics, per-target restricted/strapping tables including the
  octal-PSRAM S3 variant, claim-ID-based release.
- **panic_box + `--wrap`**: order-independent crash capture into RTC memory with
  magic/version validation — and PanicBoxHooks.cpp documents *why* the first attempt (weak
  hook overrides) silently linked nothing.
- **Test vectors from an independent source**: `test/host` checks the protocol layer against
  vectors transcribed from the ISC-licensed keyble reference, "nothing reuses the firmware's
  own reasoning."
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
HomeKitLock.cpp:493-496 claims "iterate over a snapshot copy since removeIssuerIfItExists
locks internally" — but `issuers()` returns a `ddk::span` (ReaderDataManager.cpp:221-223;
Span.h:29-130 is a non-owning pointer+size view), copied **without the mutex**. Then:

- `removeIssuerIfExists()` (line 504) erases from the live vector *during* the range-for:
  stale span end, reads of moved/destroyed `Issuer` objects (formally UB; mostly benign today
  because capacity doesn't shrink).
- Concurrently, `deleteAllReaderData()` from the HTTP `/reset_hk_pair` handler
  (WebServerManager.cpp:1535, httpd task) or serial debug command `'D'` (HomeKitLock.cpp:279)
  does `issuers_.clear()` — freeing the buffer the HomeSpan task is iterating → **UAF**.

*Fix:* use the `snapshot()` accessor that exists precisely for this
(ReaderDataManager.hpp:31-32), or copy the issuer IDs under the mutex.

**M3 — `NvsCredentialStore::reader_identity()` read cross-thread without its lock**
The accessor is documented "non-locking" (ReaderDataManager.cpp:208-213), yet it's called from
the event-loop task (NfcManager.cpp:129) and the polling task (:305, :466) while writers
mutate `identity_` under `mutex_`: `provision_identity()` (:215, during pairing),
`eraseReaderKey()` (:320, via HKServices.cpp:169 on the HAP task), `load()` (:260). A
vector-of-vectors read concurrent with a write is a data race; an erase mid-tap can free a
buffer the poll task is copying. *Fix:* take `snapshot()` in the poll task and event handler
(the copy is cheap; only P-256 session *construction* is expensive, and that's already
cached).

**M4 — MqttManager: unsynchronized `std::string`/`bool` across two tasks**

- `m_lastStatePayload` (MqttManager.hpp:185) is written by `esp_mqtt_task` in
  `answerStateQuery()` (MqttManager.cpp:426) and by the event-loop task in
  `publishLockState()` (:668-669). A broker reconnect coinciding with a bolt move = concurrent
  `std::string` mutation → possible heap corruption.
- `m_lastErrorMessage` (hpp:191) written on the mqtt task (:951); `getLastErrorMessage()`
  hands out a **const reference** (hpp:66) read from web/WS tasks — reader can hold a
  reference to a buffer being reassigned.
- `m_isConnected` (hpp:168) is a plain bool written on the mqtt task (:257, :263, :354) — the
  header already includes `<atomic>` and uses it for `m_publishCount`, so this is an
  oversight.

*Fix:* `std::atomic<bool>` for `m_isConnected`; mutex (or atomic state code + format-on-read)
for the two strings.

**M5 — `AccessCodeManager::update_code()` bypasses all validation**
`add_code()` runs `validate_constraints()` — length, digits-only, duplicates
(AccessCodeManager.cpp:255-265) — but `update_code()` (:341-374) assigns **any** string at
:358. Via the HomeKit AccessCode control point (HKServices.cpp:231-245), a paired controller
can set a duplicate or non-digit code. Consequence: two entries can hold the same code, so
**removing one leaves the other working** — a revocation that silently doesn't revoke. Also,
`save_codes()` return values are ignored at :294, :329, :360 — the TLV response claims success
even when NVS persistence failed (in-memory and flash diverge until reboot).
*Fix:* run `validate_constraints` in update (excluding self-match), and propagate save failure
into the response status.

### Low–Medium

**L1 — OTA upload can be stalled forever, blocking all future OTA**
`otaTask` loops indefinitely on `HTTPD_SOCK_ERR_TIMEOUT` (WebServerManager.cpp:3443-3444) with
no overall deadline. A client that opens `/ota/*` and stalls without closing keeps
`m_otaInProgress` set → every subsequent upload gets 409 until reboot. With `webAuthEnabled`
off by default, any LAN client can do this. *Fix:* bounded consecutive-timeout count or a
wall-clock cap.
Related: the LITTLEFS OTA error path leaves the spiffs partition **erased and unmounted**
(:3429-3433 erase; error path :3516 never remounts) — web assets are gone until the next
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
  returns; memory and NVS can diverge silently on write failure (same pattern as M5's
  save_codes).
- **L6** — `components/eqiva_ble/src/runner.cpp`: dead members `m_generation`/
  `m_notificationsConfirmed`; `hostUp()` is a plain bool written from the NimBLE task;
  `dropLink()`/`setPersistent()` are public and not held against a running job by
  `m_jobMutex` (mitigated by `linkUp()` re-checks).
- **L7** — WebServerManager `handleSaveConfig` (~:1108) does a single `httpd_req_recv` — a
  body arriving in two TCP segments yields "Invalid JSON". Loop until `content_len` is consumed
  (the OTA task already does this correctly).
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
  `keypadMaxCodeLength`.
- **L11** — AccessCodeManager.cpp:84-87: `init()` reads msgpack union members (`.via.u64`,
  `.via.str`) without per-element type checks; a corrupt NVS blob misreads the union.
  Local-only vector, but the rest of the file is more defensive.
- **L12** — app_event_loop.cpp:42-46: `publish()` silently **truncates** payloads >256 B (logs
  "truncating", then delivers the truncated bytes → subscriber deserialization fails
  mysteriously). Rejecting would be more honest; today's payloads fit, but it's a landmine for
  any future JSON-ish event.
- **L13** — NfcManager.cpp:459-461: `while (state != Done && state != Failed) state =
  profile.step(...)` has no iteration cap — a non-terminal step in the DDK hangs the poll task
  (watchdog or nothing). Also the `err:` label / `goto` shape at :237-241 reads like a bug
  though it works.
- **L14** — LockManager.cpp:152-155: `(gpioActionMomentaryEnabled | gpioActionPin) == 255`
  treats a configured pin as "unset" whenever `pin | flag == 255` (e.g. pin 252–255 with flag
  bits set). Unreachable with valid GPIO numbers on either target, but sentinel-by-OR
  arithmetic is fragile — prefer `pin == PIN_UNSET`.
- **L15** — **CI never runs the host test suite.** `test/host` (1,064 lines of protocol checks
  against independently-generated vectors) is excellent and hardware-free, but no workflow in
  `.github/workflows/` invokes it — pr.yml builds 4 targets and nothing else. A 2-minute
  `cmake` job on PRs would protect the one layer where regressions are cheapest to catch.

## Security posture summary

| Area | State |
|---|---|
| HTTP auth | Off by default (`webAuthEnabled`); all sensitive handlers gated when on; passwords masked in all JSON output |
| OTA | Size-gated, single-flight, image-validated, rollback-armed + confirmed; stall-DoS gap (L1) |
| Flash/NVS secrets | Plaintext by default; coherent encrypted variant (release flash-enc + NVS enc + nvs_keys) |
| MQTT TLS | CA cert mandatory (configureSSL fails without it); `allowInsecure` skips only the CN check, with a warning log |
| Key material lifecycle | Wiped on last-controller-removal; `deleteAllReaderData`/`eraseReaderKey` paths clean |
| BLE | Central-only, SM off (app-layer auth), single connection — minimal attack surface |

## Suggested priority order

1. **M1** — one-line member initializers + guard at HomeKitLock.cpp:159 (latent UB, trivial fix).
2. **M2** — swap the aliased span for `snapshot()` in `controllerCallback()` (real UAF window).
3. **M4 + M3** — atomics/mutex for MQTT status members; `snapshot()` in the NFC hot path.
4. **M5** — validation in `update_code` + honor `save_codes()` failures (revocation semantics).
5. **L15** — wire `test/host` into PR CI.
6. **L1** — OTA stall deadline; littlefs error-path remount.
7. The Low batch — mostly one-liners (L9 shift, L10 cap, L7 recv loop, L12 reject-not-truncate).

Nothing here blocks merging or shipping; the Medium items are worth a single cleanup pass
since each is small and localized.