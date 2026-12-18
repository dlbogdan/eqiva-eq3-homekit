# Upstream / Third-Party Fix PR Drafts

This file tracks fixes made to code that does not belong to this repository: upstream
projects, vendored components, and git submodules (including submodules of submodules).

**Rule:** every such fix must have a corresponding entry here with a ready-to-use PR
draft. When the review-fix plan is complete, open/update the upstream PRs from these
drafts and bump the submodule pins and `README.md` pin table once they land.

## Upstream-base check (`rednblkx/HomeKey-ESP32`)

Most of `main/` is inherited from `rednblkx/HomeKey-ESP32` (this fork started from
v0.9 at `1bc425ff69b6627f5669b2a0a2d7fdeafe7454fc`; the fetched `upstream/main` is
`e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`). M7 (`KeypadManager`) was only recognized
as an upstream fix after the fact because the file is byte-identical upstream.

Before closing any remaining finding in `CODE_REVIEW_FIX_PLAN.md`, check whether the
affected code also exists in upstream `main`, even when this fork has diverged in
other parts of the same file:

```sh
git cat-file -e upstream/main:<path>
git diff e9dea34 upstream/main -- <path>
git show upstream/main:<path>
```

If the bug is present upstream, add a ready-to-use draft entry here alongside the
fork fix, keeping fork-only test/bench routes out of the upstream patch. Known
shared candidates to audit as their findings are reached:

- L10 `main/KeypadManager.cpp` and L12 `main/app_event_loop.cpp` — currently
  identical to upstream, so their fixes should be drafted upstream too.
- M1, M2/M3, M4, M5/M9, L1, L7, L8, L9, L11, L13, L14, L16, L17 — corresponding
  files exist upstream (`HomeKitLock`, `ReaderDataManager`, `MqttManager`,
  `AccessCodeManager`, `WebServerManager`, `HardwareManager`, `NfcManager`,
  `LockManager`, `ConfigManager`); compare the specific functions against
  `upstream/main` before treating a fix as fork-only.
- L2 `components/dns_server` — present upstream; diff the shutdown code before
  deciding.
- Fork-only (not present upstream): `EqivaController`, `EqivaStore`,
  `components/eqiva`, `components/eqiva_ble`.

### Check results, as findings are reached

- **Checked, fork-only — no draft needed:** M8, L3, L4, L5, L18 and the runner part of L6.
  `git cat-file -e upstream/main:main/EqivaController.cpp` and
  `git cat-file -e upstream/main:components/eqiva_ble/include/eqiva_ble/runner.hpp` both
  answer "exists on disk, but not in `upstream/main`", and
  `git ls-tree -r --name-only upstream/main | grep -i eqiva` returns nothing (the only
  `eqiva` paths in the tree are ours). So `EqivaPairingPolicy`/`PairGate`,
  `Trigger::Forget`, `EqivaSnapshotState` and the atomic `m_persistent` / `m_cccdMode` /
  host-up latch in `components/eqiva_ble` have no upstream counterpart to send. L3/L4
  live in `components/eqiva` and L5 in `EqivaStore`; neither path exists upstream. L15 is
  this repository's own CI (`.github/workflows/host-checks.yml` + `pr.yml`/`esp32.yml`).
- **Checked, upstream — drafts written:** M1, M6 and M3 (the two DigitalDoorKey drafts),
  M7, M2 + M3, M5 + M9, M4, L7, L16, L1, L17, L2, L8, L9, L10, L11, L12, L13, L14 — see
  the Status table below.
- **Checked for L8–L14:** all seven findings are present in upstream `main`
  (`WebServerManager::basicAuth` compares `std::string ==`; `HardwareManager` uses
  `1U << pin`, plain `m_altActionArmed` and unchecked `xTaskCreateUniversal` /
  `esp_timer_start_once`; `KeypadManager` appends to unbounded `code_buffer` without
  reading `keypadMaxCodeLength`; `AccessCodeManager::init()` reads msgpack union
  members without field type checks; `AppEventLoop::publish()` truncates payloads over
  256 B; `NfcManager` has the unbounded `while` step loop and `goto err`; `LockManager`
  uses the `(... | gpioActionPin) == 255` sentinel). Drafts are below; L9/L14 share the
  new `HardwarePolicy.hpp`, L10 overlaps the M7 draft in `KeypadManager`, L11 depends on
  the M5/M9 draft's `AccessCodeTable.hpp` (or can carry the `AccessCode` struct itself),
  and L9 overlaps the L17 draft in `HardwareManager`.
- **Checked for L2:** `git show upstream/main:components/dns_server/dns_server.c` has the
  same `stop_dns_server()` (`started = false; vTaskDelete(handle->task); free(handle);`),
  the same self-deleting task and the same unchecked `xTaskCreate`; the fork differs only
  in the bind-retry loop and the 8192 B stack. The component is the ESP-IDF
  captive-portal example verbatim, and `examples/protocols/http_server/captive_portal/`
  in IDF v5.5.6 still carries the identical shutdown code, so the same patch is worth
  offering upstream in both places.

## Status

| Project | Path | Base commit | Fix | Status |
|---|---|---|---|---|
| `rednblkx/DigitalDoorKey` | `components/DigitalDoorKey` | `28e5a13df5684ae6620402ca89cf106bde718845` | M6 — HomeKey `Profile::finalize()` returns `Done` with null issuer/endpoint | Draft ready, not opened |
| `rednblkx/DigitalDoorKey` | `components/DigitalDoorKey` | `28e5a13df5684ae6620402ca89cf106bde718845` | M3 — `CredentialStore::save()` result ignored; `AuthOutcome` aliases store vectors | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/KeypadManager.cpp`, `main/include/KeypadManager.hpp` | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | M7 — `KeypadManager::begin()` discards acquired GPIO leases | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/ReaderDataManager.*`, `main/HomeKitLock.cpp`, `main/NfcManager.*`, `main/HKServices.cpp`, `main/WebServerManager.cpp` | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | M2 + M3 — `NvsCredentialStore` locking/snapshots, serialized saves, safe issuer sync | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/AccessCodeManager.cpp`, `main/include/AccessCodeManager.hpp`, `main/include/AccessCodeTable.hpp` (new), `main/HomeKitLock.cpp`, `main/WebServerManager.cpp` | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | M5 + M9 — access-code update validation/save failures, locking, unpair purge | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/MqttManager.cpp`, `main/include/MqttManager.hpp`, `main/WebServerManager.cpp` | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | M4 — MQTT status `bool`/error code/error message read across tasks without synchronization | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/WebServerManager.cpp`, `main/include/HttpBodyReader.hpp` (new) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L7 — config/captive-portal POST handlers assume one `httpd_req_recv()` delivers the whole body | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/WebServerManager.cpp`, `main/include/HttpAsyncRequest.hpp` (new) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L16 — captive-portal save task-creation failure replies on the original request after completing the async copy | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/WebServerManager.cpp`, `main/include/HttpBodyReader.hpp` (new, shared with L7 draft) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L1 — OTA receive loop retries socket timeouts forever; LittleFS error path leaves partition erased/unmounted | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/ConfigManager.*`, `main/include/ConfigSnapshot.hpp` (new), `main/WebServerManager.cpp`, `main/HardwareManager.*`, `main/LockManager.*`, `main/MqttManager.*`, `main/HomeKitLock.cpp`, `main/main.cpp` | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L17 — `ConfigManager` exposes mutable config without synchronization; `handleSaveConfig` publishes events before persistence | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `components/dns_server/dns_server.c`, `components/dns_server/include/dns_lifecycle.h` (new) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L2 — `stop_dns_server()` deletes the responder task (which deletes itself) and frees the handle it is still reading; unchecked `xTaskCreate`; plain `bool started` | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/WebServerManager.cpp`, `main/include/BasicAuth.hpp` (new) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L8 — HTTP Basic credential compare uses `std::string ==` instead of a length-checked constant-time compare | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/HardwareManager.cpp`, `main/include/HardwareManager.hpp`, `main/include/HardwarePolicy.hpp` (new) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L9 — `1U << pin` UB for GPIO ≥32, plain `m_altActionArmed` across tasks, unchecked task/timer creation | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/KeypadManager.cpp`, `main/include/KeypadManager.hpp`, `main/include/KeypadEntry.hpp` (new) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L10 — keypad code buffer unbounded (grows forever; ignores `keypadMaxCodeLength`) | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/AccessCodeManager.cpp`, `main/include/AccessCodeCodec.hpp` (new) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L11 — `init()` reads msgpack union members without field type/length checks | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/app_event_loop.cpp`, `main/include/AppEventPayload.hpp` (new) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L12 — `publish()` silently truncates payloads over 256 bytes instead of rejecting them | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/NfcManager.cpp`, `main/include/EqivaFlow.hpp` (new) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L13 — HomeKey profile step loop is unbounded; `initializeReader()` uses a `goto` | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/LockManager.cpp`, `main/include/HardwarePolicy.hpp` (new, shared with L9) | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | L14 — `(... \| gpioActionPin) == 255` sentinel-by-OR treats configured pins 252–255 as unset | Draft ready, not opened |
| `rednblkx/HomeKey-ESP32` | `main/HomeKitLock.cpp`, `main/include/HomeKitLock.hpp` | `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793` | M1 — uninitialized `SpanCharacteristic*` members dereferenced from event handlers before services exist | Draft ready, not opened |

---

## Entry template

```markdown
## <project> — <short fix title>

- Project / repo:
- Local path:
- Base commit:
- Related finding:
- Files changed:
- Status: Draft | Opened <url> | Merged <sha> | Pin bumped

### PR title

### PR description
(summary, root cause, changes, tests, compatibility notes)

### Verification performed
- ...
```

---

## `rednblkx/DigitalDoorKey` — fail HomeKey `finalize()` when issuer/endpoint is missing

- **Project / repo:** `rednblkx/DigitalDoorKey`
- **Local path:** `components/DigitalDoorKey`
- **Base commit:** `28e5a13df5684ae6620402ca89cf106bde718845`
- **Related finding:** M6 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `src/homekey/Profile.cpp`
  - `src/auth/AttestationAuth.cpp`
  - `tests/CMakeLists.txt`
  - `tests/homekey_finalize_test.cpp` (new)
- **Status:** Draft ready, not opened

### PR title

`fix(homekey): fail finalize when issuer or endpoint is missing`

### PR description

**Summary**

`ddk::homekey::Profile::finalize()` sets `outcome.state = FlowState::Done` before
looking up the authenticated issuer and endpoint in the credential store. If either
lookup fails (for example because the store was erased, reset, or re-provisioned
between authentication and finalize), it logs a warning but returns `Done` with null
`issuer`/`endpoint` pointers. Because `AuthOutcome::operator bool()` only checks
`state == FlowState::Done`, callers treat this as a successful authentication and
dereference the null pointers.

**Changes**

- `Profile::finalize()` now converts a failed issuer/endpoint lookup into:
  - `outcome.state = FlowState::Failed`
  - `outcome.reason = FailureReason::AccessCredentialNotFound`
  - both `outcome.issuer` and `outcome.endpoint` reset/empty
- `AuthOutcome` stores owned `std::optional<Issuer>` / `std::optional<Endpoint>`
  copies (shared with the M3 DDK draft below), so a success outcome never aliases
  the credential store's vectors; `operator bool()` requires both copies present.
- Removed the unused `esp_random.h` include from `src/homekey/Profile.cpp`.
- Guarded the ESP-IDF-only log headers in `src/auth/AttestationAuth.cpp` with
  `CONFIG_IDF_CMAKE`, matching the existing `esp_random.h` guard and making the
  HomeKey profile sources buildable in the host test suite.
- Added `tests/homekey_finalize_test.cpp`:
  - authenticates a FAST-flow HomeKey transaction against a fake store/channel;
  - verifies a valid finalize returns `Done` with copies of the issuer/endpoint;
  - removes the endpoint and verifies finalize returns
    `Failed` / `AccessCredentialNotFound` with both optional copies empty;
  - removes the issuer and verifies the same failure behavior;
  - verifies the earlier success outcome remains intact after the store is cleared.
- Added `homekey_under_test` in `tests/CMakeLists.txt` and registered
  `homekey_finalize_test` with CTest. The library is separate from
  `ddk_under_test` so existing Aliro test binaries are unchanged.

**Tests**

```sh
cmake -S tests -B /tmp/opencode/ddk-build -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/ddk-build --parallel
ctest --test-dir /tmp/opencode/ddk-build -R homekey_finalize_test --output-on-failure
```

### Verification performed

- `homekey_finalize_test` passes on the host.
- Existing Aliro/NDEF/span DDK host tests remain unchanged; `aliro_ble_flow_test`
  has pre-existing timing-sensitive failures on this machine unrelated to this
  change.
- Firmware app builds pass for `pico32` and `tinys3` with the DigitalDoorKey change.

---

## `rednblkx/DigitalDoorKey` — make credential save failures observable and outcomes own their credential copies

- **Project / repo:** `rednblkx/DigitalDoorKey`
- **Local path:** `components/DigitalDoorKey`
- **Base commit:** `28e5a13df5684ae6620402ca89cf106bde718845`
- **Related finding:** M2 + M3 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `include/ddk/store/CredentialStore.h`
  - `include/ddk/store/Issuer.h`
  - `include/ddk/session/AuthOutcome.h`
  - `src/homekey/Profile.cpp`
  - `src/aliro/Profile.cpp`
  - `src/utils/HK_HomeKit.cpp`
  - `tests/CMakeLists.txt`
  - `tests/homekey_finalize_test.cpp`
  - `tests/harness/aliro_test_endpoint.hpp`
  - `tests/aliro_fast_flow_test.cpp`
  - `tests/aliro_standard_flow_test.cpp`
  - `tests/aliro_stepup_flow_test.cpp`
  - `tests/aliro_ble_flow_test.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(store): report save failures and stop returning aliases to store data`

### PR description

**Summary**

The credential-store boundary hid write failures and returned pointers into
mutable store vectors:

- `ddk::CredentialStore::save()` returned `void`, so profile/HomeKit provisioning
  code could not tell that a persistent-key or credential update failed to persist.
- `AuthOutcome` carried raw `Issuer*`/`Endpoint*` pointers produced by
  `Profile::finalize()`. Those pointers aliased the live credential vector and could
  dangle if the store was erased, reset, or re-provisioned while the outcome was
  still in use. `Profile::finalize()` also reported failure with `Done` state when
  the lookup disappeared (fixed in the M6 draft above).

**Changes**

- `CredentialStore::save()` now returns `bool`, with all in-tree overrides and
  call sites updated to check/log the result. `HK_HomeKit` provisioning returns
  `OUT_OF_RESOURCES` and `set_reader_key()` returns `-1` on persistence failure;
  HomeKey/Aliro profile updates log the failure.
- `AuthOutcome` now owns `std::optional<Issuer>` and `std::optional<Endpoint>`
  copies instead of raw pointers; `operator bool()` requires `Done` and both copies
  present. HomeKey and Aliro `Profile::finalize()` copy the matched issuer/endpoint
  and fail with `AccessCredentialNotFound` if either is missing.
- Added `#pragma once` to `Issuer.h` (it was include-guarded only by include-order
  convention) so `AuthOutcome.h` can safely include it.
- Updated DDK host tests to assert endpoint IDs / `has_value()` instead of store
  pointer identity, and added an assertion that a prior success outcome survives
  clearing the store.

**Tests**

```sh
cmake -S tests -B /tmp/opencode/ddk-build -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/ddk-build --parallel
ctest --test-dir /tmp/opencode/ddk-build --output-on-failure
```

### Verification performed

- `homekey_finalize_test` and the Aliro NFC flow tests pass on the host.
- `aliro_ble_flow_test` retains the pre-existing timing-sensitive failures on this
  machine noted in the M6 draft; the other 12 DDK host tests pass.
- Firmware app builds pass with the DigitalDoorKey change.

---

## `rednblkx/HomeKey-ESP32` — keep KeypadManager GPIO leases for the keypad lifetime

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/KeypadManager.cpp`, `main/include/KeypadManager.hpp`
  (inherited from the upstream base; identical to `upstream/main` at `e73fbe9`)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** M7 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/KeypadManager.cpp`
  - `main/include/KeypadManager.hpp`
- **Status:** Draft ready, not opened

### PR title

`fix(keypad): keep GPIO leases for the keypad lifetime`

### PR description

**Summary**

`KeypadManager::begin()` acquires each keypad row and column through
`GPIOAllocator`, but stores the returned `GPIOLease` only in a loop-local
variable. The lease is destroyed at the end of every iteration, releasing the
allocator claim and running `~PinControl()` (`gpio_reset_pin()`) before
`keyboard_button_create()` configures the pins. The keypad may still scan
because the driver configures the pins itself, but as far as `GPIOAllocator` is
concerned every keypad pin is unowned: conflict validation, `owner_of()`,
settings validation and future pin reconfiguration cannot see the keypad pins.

**Changes**

- Add `std::vector<GPIOAllocator::GPIOLease> leases_` to `KeypadManager` and
  include `GPIOAllocator.hpp` / `<vector>` in the header.
- Store each successful acquire in `leases_`; clear `out_gpios`, `in_gpios` and
  `leases_` at the start of `begin()` so a retry starts clean.
- Roll back all already-acquired leases if a later row/column acquisition fails
  or `keyboard_button_create()` fails.
- Release the leases in `end()` after `keyboard_button_delete()` has stopped the
  scanner touching the pins.

**Tests**

The fork's host test suite adds `keypad_lease_test` (compiled with small fake
IDF headers) covering active keypad ownership and conflict validation, release
in `end()`, rollback on partial acquisition failure, and rollback on driver
creation failure followed by a successful retry:

```sh
cmake -S test/host -B build-host && cmake --build build-host
ctest --test-dir build-host -R keypad_lease_test --output-on-failure
```

Upstream-compatible bench check with `keypadEnabled` and a wired keypad: the
allocator ownership query reports `KEYPAD_ROW` / `KEYPAD_COL` while the keypad
is active, saving another pin function onto a keypad pin is rejected with an
ownership error, keypad codes still arrive, and pins are unowned after
disabling/rebooting.

### Verification performed

- `keypad_lease_test` passes on the host (66 checks, 0 failures).
- Existing host tests still pass (`eqiva_host_tests`, `hapbuf_equiv`).
- Firmware offline-verified builds pass for `pico32` and `tinys3`.
- Bench verification on a keypad-wired board has not been run yet.
- The fork-specific `/debug/gpio` HTTP helper is not part of this upstream
  draft; upstream's existing serial `G` command / allocator checks cover it.

---

## `rednblkx/HomeKey-ESP32` — lock the credential store and remove live spans from cross-task readers

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/ReaderDataManager.cpp`, `main/include/ReaderDataManager.hpp`,
  `main/include/SnapshotCredentialStore.hpp` (new), `main/HomeKitLock.cpp`,
  `main/NfcManager.cpp`, `main/include/NfcManager.hpp`, `main/HKServices.cpp`,
  `main/WebServerManager.cpp` (inherited from upstream base; `ReaderDataManager`
  and `HomeKitLock` have small fork divergences noted below)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** M2 + M3 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/ReaderDataManager.cpp`
  - `main/include/ReaderDataManager.hpp`
  - `main/include/SnapshotCredentialStore.hpp` (new)
  - `main/HomeKitLock.cpp`
  - `main/NfcManager.cpp`
  - `main/include/NfcManager.hpp`
  - `main/HKServices.cpp`
  - `main/WebServerManager.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(credentials): lock NvsCredentialStore and use snapshot copies across tasks`

### PR description

**Summary**

`NvsCredentialStore` was not a thread-safe `ddk::CredentialStore`:

- `provision_identity()` mutated `identity_` without `mutex_`.
- `reader_identity()` returned a live reference and `issuers()` a non-owning
  `ddk::span`, read from the NFC polling task, the HTTP task and the HomeSpan task
  while pair/unpair/reset erased the same storage — a data race and use-after-free
  window for active sessions.
- `save()` packed under `mutex_`, released it, then called `nvs_set_blob()` and
  `nvs_commit()`, so two concurrent saves could commit an older snapshot last.
- `eraseReaderKey()`/`deleteAllReaderData()` updated RAM before NVS and the latter
  could return failure after clearing RAM; callers ignored the result.
- `HomeKitLock::controllerCallback()` iterated a comment-called "snapshot" that was
  actually the live issuer span while calling `removeIssuerIfExists()` (and a
  concurrent `/reset_hk_pair` could clear the vector during the loop).

**Changes**

- `NvsCredentialStore` now owns all state behind `mutex_` with copy-on-read APIs:
  `snapshot([generation])`, `identitySnapshot()`, `issuersSnapshot()` and a
  `generation()` counter bumped on every state change.
- `provision_identity()`, `addIssuerIfNotExists()`/`removeIssuerIfExists()` take the
  lock. `save()` is serialized from pack through `nvs_set_blob()`+`nvs_commit()`
  while holding the lock and returns `bool`. `eraseReaderKey()` and
  `deleteAllReaderData()` persist/commit first and only update RAM on success.
- Added `main/include/SnapshotCredentialStore.hpp`: a session-owned
  `ddk::CredentialStore` over a copied snapshot. `save()` merges identity
  provisioning and endpoint additions/updates/removals back into the backing store
  atomically (`commitSessionChanges()`), never resurrecting concurrently removed
  issuers/endpoints and returning `false` without RAM/NVS changes on failure.
- `NfcManager` builds each auth `Session` on its own `SnapshotCredentialStore`,
  checks the store `generation()` plus the event generation before reusing a cached
  precomputed session (so revocations/provisioning invalidate it), and reads reader
  identity through copy snapshots.
- `HomeKitLock::controllerCallback()` copies issuer IDs from `snapshot()`, computes
  removals with a pure `issuersToRemove()` helper, removes by ID, and calls the
  serialized `save()` once; the debug `P` command and `NfcManager` ECP/read paths use
  copies too.
- `HKServices` runs `HK_HomeKit` provisioning against a `SnapshotCredentialStore`;
  `HomeKitLock`/`WebServerManager` log failed wipe/reset calls.
- Upstream file notes: this fork's `ReaderDataManager.cpp` uses `PackedBlob` and
  cannot be copied verbatim — upstream should keep its existing msgpack `sbuffer`
  codec, just move the pack+`nvs_set_blob`+`nvs_commit` under the lock and return
  `bool`. The fork-only host test harness/fake NVS is intentionally not part of this
  upstream draft.

**Dependencies**

- The `SnapshotCredentialStore` wrapper and `save()` result checks expect the
  companion `rednblkx/DigitalDoorKey` M3 draft above (`bool save()` and owned
  `AuthOutcome` copies). With the old API, adapt `save()` logging accordingly.

**Tests**

Fork-side regression coverage (not included in this upstream draft):
`credential_store_test` exercises concurrent provision/add/remove/erase/delete/save/
snapshot with the fake NVS backend, slow-save ordering, NVS failure rollback and
erase-key persistence; `credential_store_tsan_test` runs the same concurrency test
under ThreadSanitizer; `eqiva_host_tests` covers the `issuersToRemove` table.

Upstream-compatible manual check on hardware: run `/reset_hk_pair` and unpair the
last HomeKit controller repeatedly during an NFC tap/poll loop; no panic, `/config?
type=hkinfo` stays consistent, and re-pairing works.

### Verification performed

- `credential_store_test`: 121 checks, 0 failures.
- `credential_store_tsan_test` (ThreadSanitizer): 121 checks, 0 failures (run with
  `setarch $(uname -m) -R` on this machine to avoid the TSAN ASLR mapping check).
- `eqiva_host_tests` passes (includes the new issuer-sync table).
- Firmware app builds pass for `pico32` and `tinys3`.
- Bench stress on a physical board has not been run yet.

---

## `rednblkx/HomeKey-ESP32` — validate access-code updates, persist atomically, lock the table and wipe on every unpair path

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/AccessCodeManager.cpp`, `main/include/AccessCodeManager.hpp`,
  `main/include/AccessCodeTable.hpp` (new), `main/HomeKitLock.cpp`,
  `main/WebServerManager.cpp` (inherited from the upstream base at `e73fbe9`)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** M5 + M9 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/AccessCodeTable.hpp` (new)
  - `main/include/AccessCodeManager.hpp`
  - `main/AccessCodeManager.cpp`
  - `main/HomeKitLock.cpp`
  - `main/WebServerManager.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(access-codes): validate updates, persist atomically and wipe on every unpair`

### PR description

**Summary**

The HomeKit Access Code control point and keypad path had four related gaps:

- `update_code()` bypassed every validation rule that `add_code()` enforced, so a
  controller could create a duplicate or non-digit entry; removing one duplicate
  then left the other PIN working (a revocation that silently did not revoke).
- `save_codes()`/`purge_codes()` ignored persistence failures or returned
  `void`: the TLV response reported success after a failed NVS write, and a
  failed purge cleared RAM before the erase failed, leaving RAM and NVS
  divergent until reboot.
- `validateCode()` ran from the event/keypad task while `handle_write()` and
  `purge_codes()` mutated the same `std::vector` from the HomeSpan/serial/HTTP
  tasks, which is a data race and iterator-invalidation use-after-free.
- The last-admin-controller wipe only purged access codes through the optional
  live `AccessCodeManager`, which exists only when the keypad was enabled at
  boot. With the keyboard disabled, old codes stayed in NVS and worked as soon
  as the keypad was enabled later. The `/reset_hk_pair` route calls HomeSpan's
  `H` command (which erases pairing NVS and restarts without firing the
  controller callback), so that path also skipped the wipe.

**Changes**

- Added `main/include/AccessCodeTable.hpp`, free of ESP-IDF/NVS/TLV types:
  code validation (length, digits, duplicates with an `ignoreId` for updates),
  add/update/remove/list/read, ID allocation, max-code enforcement, and a
  snapshot/swap persistence model driven by caller-provided persist/erase
  callbacks. Mutations build a candidate snapshot, persist it with no state
  lock held (so keypad validation is not blocked on flash/NVS), and only commit
  RAM on success. Persistence failure returns status `0x01` (Unknown Error)
  rather than Success and leaves both RAM and the persisted blob unchanged.
- `purge()` erases NVS first and only clears RAM when the erase succeeds;
  `AccessCodeManager::purge_codes()` now returns `bool`, and callers log/check
  it.
- Added `AccessCodeManager::erasePersistedCodes()` (hardware-independent static
  helper) and `HomeKitLock::wipeAccessCodes()` (erase persisted codes
  unconditionally, then clear the live manager when present). The
  last-admin-controller path in `HomeKitLock::controllerCallback()` and
  `WebServerManager::handleHKReset()` (before HomeSpan's `H` command) both call
  the wipe, covering `/reset_hk_pair` even when the keypad was disabled.
- `AccessCodeManager` now delegates validation/table operations to the guarded
  table and keeps its existing TLV packing helpers (`pack_tlv` /
  `append_control_response`, already fixed upstream in `95dd885`).
- No public HTTP API changes.

**Tests**

Upstream-compatible manual checks:

- As a paired controller, attempt an invalid/duplicate access-code update and
  verify the response carries an error status and the old code still works.
- Add a PIN with the keypad enabled, unpair the last admin controller while the
  keypad is disabled, reboot, enable the keypad, and verify the old PIN is
  rejected.
- Repeat with `/reset_hk_pair`, reboot, and verify old PINs are rejected and a
  fresh code can be added.

### Verification performed

- Fork host tests: `access_code_table_test` (105 checks), `access_code_manager_test`
  (68 checks: TLV responses, NVS failure rollback, purge failure/RAM-NVS
  consistency, simulated reboot) and `access_code_concurrency_test` under
  ThreadSanitizer all pass.
- `access_code_concurrency_tsan_test` run with `setarch $(uname -m) -R` on this
  machine to avoid the TSAN ASLR mapping check.
- Firmware app builds pass for `pico32` and `tinys3`.
- Bench verification on a keypad-wired board and an Apple Home controller has
  not been run yet.

**Coordination with other drafts**

- `main/HomeKitLock.cpp::controllerCallback()` is also edited by the M2/M3
  draft above (issuer snapshot/removal); apply both changes to that function.
- Upstream already carries `pack_tlv` / `append_control_response` (`95dd885`) and
  the multi-request remove loop / echoed update response (`64e96`); keep those
  upstream shapes when dropping the fork's `AccessCodeTable` extraction in.
- The fork-only host test harness/fake NVS is intentionally not part of this
  upstream draft.

---

## `rednblkx/HomeKey-ESP32` — make MQTT status fields safe to read across tasks

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/MqttManager.cpp`, `main/include/MqttManager.hpp`,
  `main/WebServerManager.cpp` (inherited from the upstream base at `e73fbe9`)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** M4 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/MqttManager.hpp`
  - `main/MqttManager.cpp`
  - `main/WebServerManager.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(mqtt): synchronize connection flag and error status across tasks`

### PR description

**Summary**

`MqttManager` shares status fields between the `esp-mqtt` task and the
HTTP/WebSocket tasks without synchronization:

- `m_isConnected` is a plain `bool` written on the MQTT task and read from
  `getDeviceMetrics()`.
- `m_lastErrorMessage` is written on the MQTT task and returned by
  `getLastErrorMessage()` as a `const std::string&`, so a reader can hold a
  reference to a buffer being reassigned; `m_lastErrorCode` is a plain field
  read at the same time.
- `getDeviceMetrics()` called `getLastErrorMessage()` twice (once for
  `.empty()`, once for `.c_str()`), which can observe two different status
  updates.

**Changes**

- `m_isConnected` is now `std::atomic<bool>`; `isConnected()` uses
  `.load()`.
- `m_lastErrorCode` and `m_lastErrorMessage` are guarded by a
  `mutable std::mutex m_statusMutex`; `publishMqttStatus()` updates both
  under the lock, and `getLastErrorCode()` / `getLastErrorMessage()` return
  copies (values) under the lock.
- `WebServerManager::getDeviceMetrics()` reads the error message into one
  local copy before checking/building the metrics JSON.

**Compatibility notes**

- `getLastErrorMessage()` changes from returning `const std::string&` to
  returning `std::string` (source-compatible for value/c_str callers; code
  storing the reference would need to take a copy, which is the point).
- This upstream patch covers the shared `MqttManager` status fields. The
  fork's `m_lastStatePayload` cache and `answerStateQuery()` reconnect publish
  are fork-only additions; in this fork they were moved into a small
  `MqttStatusState` helper and out of this upstream draft.

**Tests**

Upstream-compatible manual check on hardware:

- Reconnect the broker or break the network while toggling a lock over MQTT
  and polling `/debug/watch` / the metrics payload; verify `mqtt_connected`
  and `mqtt_error_message` transition cleanly and no crash occurs.
- Build all profiles (`pico32`, `tinys3`).

### Verification performed

- Fork host suite: `mqtt_status_state_test` passes (38 checks, 0 failures) and
  `mqtt_status_state_tsan_test` passes under ThreadSanitizer with
  `setarch $(uname -m) -R` (ASLR workaround on this machine).
- Fork firmware builds pass for `pico32` and `tinys3`.
- Bench MQTT reconnect/poll stress has not been run yet.

---

## `rednblkx/HomeKey-ESP32` — read complete HTTP request bodies in config handlers

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/WebServerManager.cpp`, `main/include/HttpBodyReader.hpp` (new)
  (shared handlers inherited from upstream at `e73fbe9`)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L7 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/HttpBodyReader.hpp` (new)
  - `main/WebServerManager.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(http): read complete request bodies with bounded timeout/deadline`

### PR description

**Summary**

`WebServerManager::handleSaveConfig()` and
`WebServerManager::handleSaveCaptivePortalConfig()` each call
`httpd_req_recv()` once and assume the whole body arrived in that call. TCP may
split a POST body across segments (or deliver only part of it before a socket
timeout), so a valid split body is truncated: JSON parsing fails with "Invalid
JSON" and the unread remainder stays on the keep-alive connection, corrupting
the next request. `handleSaveConfig()` also returns `ESP_FAIL` without sending
any response when the single receive returns `<= 0`.

**Changes**

- Added `main/include/HttpBodyReader.hpp`, free of ESP-IDF types:
  - `httpbody::readFixedLength(contentLength, maxLength, out, recv, nowMs,
    policy)` loops until all `content_len` bytes are received, NUL-terminates
    the output, rejects `content_len > maxLength` before receiving, and reports
    peer close / receive error / timeout / deadline separately.
  - `httpbody::ReceiveBudget` enforces both a bounded number of consecutive
    `HTTPD_SOCK_ERR_TIMEOUT` retries (default 3) and a wall-clock no-progress
    deadline (default 15 s), resetting both whenever a chunk arrives, so a slow
    live client can finish while a stalled one cannot hold the handler forever.
    The policy is reusable by the OTA receive loop.
- `WebServerManager.cpp` includes `HttpBodyReader.hpp` and adds a small local
  `readHttpBody()` wrapper that adapts `httpd_req_recv()` (mapping
  `HTTPD_SOCK_ERR_TIMEOUT` to a timeout result) and `esp_timer_get_time()` to
  the reader; failures return the same JSON error shape with
  `413 Payload Too Large`, `408 Request Timeout` or `400 Bad Request`.
- `handleSaveConfig()` and `handleSaveCaptivePortalConfig()` now use the helper
  with their existing body limits (2048-byte buffer including the NUL; upstream's
  8192-byte `automation` limit in `handleSaveConfig()` is preserved).
- The certificate upload loop and the OTA receive loop already loop to
  `content_len` and are unchanged here; the OTA stall deadline is a separate
  finding (L1).

**Compatibility notes**

- This upstream draft covers the shared `handleSaveConfig()` and
  `handleSaveCaptivePortalConfig()` handlers. The fork also has `/eqiva/*` POST
  endpoints whose `parseJsonBody()` helper is fixed the same way; that helper
  and those routes are fork-only and intentionally omitted from this patch.
- Request size limits are unchanged; a body previously accepted (at most
  `max_content_size - 1` bytes) is still accepted, and oversized bodies still
  return `413`.

**Tests**

Fork-side host regression (not included in this upstream draft):
`http_body_reader_test` covers 1-byte and random chunking, exact
`content_len` boundary acceptance/rejection, zero-length bodies, timeout retry
then success, abort after N consecutive timeouts, progress resetting the
timeout/deadline budget, early close, receive errors and oversized callback
results.

Upstream-compatible manual check on hardware: send a POST with an explicit
`Content-Length`, write the first half of the body, sleep ~100 ms, write the
second half, then send a GET on the same keep-alive connection. Expect success
(with no reboot for `type=actions`) and a valid GET response with no leftover
body bytes; cover `/config/save?type=actions` and the captive-portal config
save. Build all profiles (`pico32`, `tinys3`).

### Verification performed

- Fork host suite: `http_body_reader_test` passes (84 checks, 0 failures);
  existing host tests still pass.
- Fork firmware builds pass for `pico32` and `tinys3`.
- Bench split-body check (`scripts/check-review-fixes-eq3.sh --http`) has not
  been run on a physical board yet.

---

## `rednblkx/HomeKey-ESP32` — answer async save launch failures on the request copy

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/WebServerManager.cpp`, `main/include/HttpAsyncRequest.hpp` (new)
  (captive-portal handler inherited from upstream at `e73fbe9`)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L16 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/HttpAsyncRequest.hpp` (new)
  - `main/WebServerManager.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(http): answer async save launch failures on the request copy`

### PR description

**Summary**

`WebServerManager::handleSaveCaptivePortalConfig()` calls
`httpd_req_async_handler_begin(req, &reqCopy)` before spawning either the Wi-Fi
or Ethernet save task. If `xTaskCreate*()` fails, both branches currently do:

```cpp
httpd_req_async_handler_complete(reqCopy);
return sendJsonError(req, "Failed to create save task");
```

Once the request has been handed to the async handler, the returned `reqCopy`
is the request that may be answered, and it must be completed exactly once
*after* the response is sent. Completing it first frees the async copy and
releases the socket, and `sendJsonError()` on the original `req` uses the
request owned by the httpd task instead of the async copy.

**Changes**

- Added `main/include/HttpAsyncRequest.hpp`, free of ESP-IDF types:
  - `httpasync::sendErrorAndComplete()` sends the error on the async request
    copy and then completes that copy exactly once (also handles void-returning
    send hooks).
  - `httpasync::failLaunch()` releases the launch guard, destroys the task
    parameters, and then sends/completes through the async copy.
- Factored the duplicated spawn/failure sequence in
  `handleSaveCaptivePortalConfig()` into one local `launchSaveTask` helper used
  by both the Wi-Fi and Ethernet branches. On `xTaskCreate*()` failure it now
  routes the JSON error through `reqCopy` before calling
  `httpd_req_async_handler_complete(reqCopy)`; the original `req` is never
  touched after `httpd_req_async_handler_begin()`.
- The fork also decrements its `m_saveInFlight` watchdog guard on this path;
  that counter is fork-only and is not part of this upstream draft.

**Compatibility notes**

- Response JSON and status code are unchanged ("Failed to create save task",
  400 Bad Request); only the request object ownership/order on the rare OOM-like
  task-creation failure path is corrected.
- No public HTTP API changes.

**Tests**

Fork-side host regression (not included in this upstream draft):
`async_http_request_test` uses a fake request/send/complete hook to verify the
error response targets the async copy (never the original request), `complete`
is called exactly once only after the response is sent, the guard/params are
torn down on failure, and the send result is propagated even when the send
returns an error.

Upstream-compatible manual checks: run the normal captive-portal Wi-Fi and
Ethernet save flow on hardware, plus the split-body HTTP bench from the L7
draft; verify normal responses and that the board remains reachable on the same
keep-alive connection. Force an `xTaskCreate*()` failure only if heap
exhaustion can be induced; otherwise the failure ordering is covered by code
review. Build all profiles (`pico32`, `tinys3`).

### Verification performed

- Fork host suite: `async_http_request_test` passes (25 checks, 0 failures);
  `http_body_reader_test` and the existing host tests still pass.
- Fork firmware builds pass for `pico32` and `tinys3`.
- Bench task-creation failure injection and split-body run have not been
  exercised on a physical board yet.

---

## `rednblkx/HomeKey-ESP32` — bound stalled OTA uploads and remount LittleFS on the error path

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/WebServerManager.cpp`, `main/include/HttpBodyReader.hpp` (new,
  shared with the L7 draft)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L1 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/WebServerManager.cpp`
  - `main/include/HttpBodyReader.hpp` (new streaming helper; same header introduced
    by the L7 draft)
- **Status:** Draft ready, not opened

### PR title

`fix(ota): bound stalled uploads and remount LittleFS on failure`

### PR description

**Summary**

`WebServerManager::otaTask()` treats `HTTPD_SOCK_ERR_TIMEOUT` as "retry forever":

```cpp
if (received == HTTPD_SOCK_ERR_TIMEOUT) {
    continue;
}
```

With esp_http_server's default 5 s receive timeout, a client that opens
`/ota/firmware` or `/ota/littlefs`, sends headers (and optionally a few bytes)
and then stalls holds `m_otaInProgress` forever: every subsequent upload gets
`409 Conflict` until reboot. `handleOTAUpload()` also erases the whole web
partition before the body arrives, and when the transfer fails the error path
never mounts LittleFS again, leaving the partition erased and unmounted.

**Changes**

- Added `httpbody::streamFixedLength()` to `HttpBodyReader.hpp` (built on the
  same `ReceiveBudget` as the fixed-length config-body reader from the L7
  draft): it consumes chunks through a callback, aborts after 3 consecutive
  receiver timeouts or 15 s without progress, resets both budgets whenever a
  byte arrives, and distinguishes Timeout/Deadline/EarlyClose/RecvFailed.
  This draft depends on the L7 draft's `HttpBodyReader.hpp`; if L7 is not
  merged yet, include that header (or land this after L7).
- `otaTask()` now uses `streamFixedLength()` with the 3-timeout / 15 s
  no-progress budget. A stalled upload fails with `"Receive timeout"`,
  aborts the OTA handle, sends the 500 JSON error and completes the async
  request instead of looping forever.
- `m_otaInProgress` is cleared before the success or error response is sent,
  so a request that received the failure response cannot race a stale `409`
  on the next upload. The task still clears the flag on every exit path.
- When an error happens after `LittleFS.end()` and the partition erase, the
  error path attempts `LittleFS.begin()`, falls back to `LittleFS.begin(true)`
  to format a mountable empty filesystem if the partial image is unmountable,
  logs whether the remount succeeded, and appends the truthful state to the
  JSON error (`LittleFS remounted...` or `LittleFS remount failed`) before
  broadcasting the final `ota_status`.

**Compatibility notes**

- Successful OTA responses, status codes, progress broadcasts and the public
  HTTP API are unchanged; only the timeout error is new (`"Receive timeout"`,
  HTTP 500), and error-path responses may append LittleFS remount state.
- `LittleFS.begin(true)` only runs after a failed remount of an already
  erased/partial web partition; a valid uploaded image still remounts via
  `LittleFS.begin()` first.
- Fork-only changes excluded from this draft: `memdiag::reportOwnStackMark()`
  and the `/ota/file` asset route.

**Tests**

Fork-side host regression (not included in this upstream draft):
`test/host/src/ota_deadline_test.cpp` covers normal chunked uploads with no
timeouts, partial reads with retried timeouts, abort after N consecutive
timeouts (and N-1 continuing), no-progress deadline (including exact-deadline
and pre-receive expiry), progress resetting both budgets, write-callback
failure, early close, receive error, oversize callback result and zero-length
content.

Upstream-compatible manual check on a spare board: open a raw-socket POST to
`/ota/littlefs?skipReboot=true`, send headers and a few bytes, then stop;
expect a 500 JSON error mentioning `Receive timeout` and the LittleFS remount
state within ~15-20 s (not hanging), then a status GET answers, a fresh
`/ota/firmware` or `/ota/littlefs` upload is not `409`, and the error path
logs the remount result. Repeat with `/ota/firmware`. Build all profiles
(`pico32`, `tinys3`).

### Verification performed

- Fork host suite: `ota_deadline_test` passes (58 checks, 0 failures);
  existing host tests still pass.
- Fork firmware builds pass for `pico32` and `tinys3`.
- Bench stall/remount script (`scripts/check-review-fixes-eq3.sh
  --destructive --ota`) validated against a mock HTTP server (HTTP 500 timeout
  plus remount text, fresh `/ota/file` not `409`, `/debug/watch` intact,
  `bootId` unchanged); not yet run on a physical board.

---

## `rednblkx/HomeKey-ESP32` — synchronize config snapshots and publish changes after persistence

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/ConfigManager.cpp`, `main/include/ConfigManager.hpp`,
  `main/include/ConfigSnapshot.hpp` (new), `main/WebServerManager.cpp`,
  `main/HardwareManager.cpp`, `main/include/HardwareManager.hpp`,
  `main/LockManager.cpp`, `main/include/LockManager.hpp`,
  `main/MqttManager.cpp`, `main/include/MqttManager.hpp`, `main/HomeKitLock.cpp`,
  `main/main.cpp` (inherited from upstream base at `e73fbe9`; the fork's
  `EqivaController`/web UI additions are not part of this fix)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L17 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/ConfigManager.hpp`
  - `main/ConfigManager.cpp`
  - `main/include/ConfigSnapshot.hpp` (new)
  - `main/WebServerManager.cpp`
  - `main/HardwareManager.cpp`
  - `main/include/HardwareManager.hpp`
  - `main/LockManager.cpp`
  - `main/include/LockManager.hpp`
  - `main/MqttManager.cpp`
  - `main/include/MqttManager.hpp`
  - `main/HomeKitLock.cpp`
  - `main/main.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(config): synchronize config access and publish changes after persistence`

### PR description

**Summary**

`ConfigManager` handed out references into mutable config members
(`getConfig<T>()`, `getMqttSslConfig()`, `getHttpsCertsConfig()`) and those
members were mutated by the HTTP handler without a lock:

- `handleSaveConfig()` published `SETUP_CODE_CHANGED` / `HW_CONFIG_CHANGED` /
  battery events *before* calling `updateFromJson()` and `saveConfig()`, so a
  failed validation or NVS write still announced a change that never persisted.
- Saves mutated the live `misc`/`actions`/`mqtt` structures before NVS
  authentication/commit, and `updateFromJson()` + `saveConfig()` were separate
  non-atomic operations, so another task could read or save a half-applied
  config.
- Other tasks held references into live config strings/maps:
  `HardwareManager` kept `const actions_config_t&` and copied NeoPixel color
  maps from its feedback task while HTTP replaced them; `LockManager` kept
  `misc`/`actions` references across tasks; `MqttManager` kept references to
  `ConfigManager` members; captive-portal save tasks ignored
  `updateFromJson()`/`saveConfig()` failures.
- `ConfigManager` also had unlocked NVS/certificate/log-level operations and no
  locking around `begin()`/`deleteConfig()`/save, so concurrent HTTP and task
  access could race.

**Changes**

- Added a mutex to `ConfigManager` and copy-on-read `snapshot<T>()` (plus
  `getConfig<T>()`, now returning a copy for source compatibility; SSL/HTTPS
  getters also return copies). All config reads/writes, NVS writes/commits and
  certificate/log-level operations are serialized through the same mutex.
- Added `main/include/ConfigSnapshot.hpp` (`configtx::snapshot`,
  `configtx::updateAndPublish`), free of ESP-IDF types: it snapshots a
  candidate copy, applies/validates it, persists it and commits live state
  under the lock, then releases the lock and invokes the publish callback only
  on success. Readers see either the old or the committed new config; failed
  validation or persistence changes nothing and emits no events.
- `ConfigManager::updateAndSaveFromJson<ConfigType>()` now performs the whole
  JSON parse -> candidate apply/validation -> NVS write/commit -> RAM commit
  cycle through that helper, and `updateFromJson()` is transactional under the
  lock as well. Failed saves leave RAM and NVS unchanged. `deleteConfig()` and
  certificate save/delete roll back RAM on NVS failure. JSON updates reject
  out-of-range numeric/array/color-map values instead of truncating/wrapping.
- `WebServerManager::handleSaveConfig()` uses `updateAndSaveFromJson()` and
  builds/publishes change events in the post-commit callback; malformed or
  out-of-range requests return an error without changing config, publishing
  events or rebooting. Captive-portal tasks use the same atomic save and report
  a save failure instead of ignoring it. All HTTP status/metrics/auth readers
  take snapshots.
- `HardwareManager` holds a `ConfigManager&` and snapshots the actions config
  at each use (feedback task, timers, alt action, lock output) instead of
  keeping a live reference; `LockManager` takes `ConfigManager&` and snapshots
  misc/actions config in its callbacks; `MqttManager` owns value copies of the
  MQTT/SSL configs and device name; `HomeKitLock` and `main.cpp` use
  `snapshot<T>()`.
- Upstream note: upstream also has the `automation_config_t` section (and the
  `automation` branch in `handleSaveConfig()` plus its event). Apply the same
  snapshot/transaction treatment to `automation_config_t` when porting this
  draft; keep upstream's existing msgpack codec and `handleSaveConfig()` body
  validation (the fork's split-body HTTP fix is a separate draft above). Fork-only
  host tests/fake NVS and the bench script are intentionally not part of this
  upstream patch.

**Compatibility notes**

- `getConfig<T>()` and `getMqttSslConfig()`/`getHttpsCertsConfig()` return
  values instead of references. Existing `const auto&`/`auto` call sites
  compile unchanged (lifetime extension / copy), but code taking the address
  of the returned reference must take a local copy.
- HTTP API responses and status codes for successful saves are unchanged; an
  out-of-range/type-invalid save now returns an error without mutating config
  or rebooting.

**Tests**

Upstream-compatible manual checks on hardware:

- Repeatedly save `type=actions` color/timing changes while tapping NFC tags
  (feedback task reads colors) and polling `/config?type=actions`; values stay
  consistent and the board does not crash.
- POST malformed, wrong-type and out-of-range actions configs and confirm an
  error response, unchanged `/config?type=actions`, and unchanged `bootId`
  (`/debug/watch`) with no reboot.

### Verification performed

- Fork host suite: `config_snapshot_test` passes (40 checks, 0 failures) and
  `config_snapshot_tsan_test` passes under ThreadSanitizer with
  `setarch $(uname -m) -R` (ASLR workaround on this machine).
- Fork firmware builds pass for `pico32` and `tinys3`.
- Bench section `scripts/check-review-fixes-eq3.sh --config` added (rotates
  actions colors/timings, rejects malformed/out-of-range saves, restores the
  original config, checks `bootId`); its Python block is syntax-checked, and a
  physical-board run with `EQ3_CONFIG_TAP_SECONDS` while tapping NFC tags is
  still to be recorded in `docs/eqiva/BENCH.md`.

---

## `rednblkx/HomeKey-ESP32` — stop the captive-portal DNS responder cooperatively

- **Project / repo:** `rednblkx/HomeKey-ESP32` (the component itself is copied from
  the ESP-IDF captive-portal example, `examples/protocols/http_server/captive_portal/
  components/dns_server`, which carries the same shutdown code at IDF v5.5.6)
- **Local path:** `components/dns_server`
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L2 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `components/dns_server/dns_server.c`
  - `components/dns_server/include/dns_lifecycle.h` (new)
- **Status:** Draft ready, not opened

### PR title

`fix(dns_server): stop the responder cooperatively instead of deleting its task`

### PR description

**Summary**

`stop_dns_server()` kills the responder task and frees the handle it is still using:

```c
void stop_dns_server(dns_server_handle_t handle)
{
    if (handle) {
        handle->started = false;
        vTaskDelete(handle->task);
        free(handle);
    }
}
```

while `dns_server_task()` ends with `vTaskDelete(NULL)` - the task deletes itself when
its loops finish. Three faults follow:

- **Dangling delete.** A stop that lands as the task exits calls `vTaskDelete()` on a
  handle that no longer names a task, and then frees the memory the exiting task may
  still be reading.
- **Deleting the caller.** `xTaskCreate`/`xTaskCreatePinnedToCore` return values are
  ignored, so on a failed create `handle->task` is NULL - and `vTaskDelete(NULL)`
  deletes the *caller*. Observed on hardware with this code: the caller was a
  teardown task, and the board went silent for the rest of the capture with its
  access point still beaconing and the web server answering with empty bodies.
- **Free under a blocked socket.** `handle->task` is normally parked in `recvfrom()`.
  Deleting a task that owns a blocked lwIP socket is what produces the hang rather
  than a panic, and the handle being freed is the one its loop dereferences.

`started` is also a plain `bool` written by one task and read by two loops in another.

**Changes**

- Shutdown is cooperative. `stop_dns_server()` clears the run flag, waits for the
  task's own exit signal, and only then destroys the semaphore and frees the handle.
  `vTaskDelete()` no longer appears in the stop path at all.
- The task reports its exit (`xSemaphoreGive()` as its last read of the handle) before
  self-deleting, so the stop caller can tell "gone" from "still inside the socket loop".
- If the exit signal does not arrive within `DNS_STOP_WAIT_MS` (3 s), the handle is
  left allocated and the situation is logged. That is a deliberate, bounded leak: the
  alternative is the use-after-free above. Calling `stop_dns_server()` again retries the
  wait, and no number of calls can free the handle twice.
- The shutdown decision lives in `include/dns_lifecycle.h` - a five-state machine
  (IDLE / RUNNING / STOPPING / TASK_EXITED / FREED) over events (task created, start
  failed, stop asked, wait succeeded, wait timed out, task exited) that returns the
  actions the caller must take. Freeing is only ever offered after an observed task
  exit, or in the start-failure unwind where nothing ran. `dns_server.c` applies those
  events with a compare-exchange on an `atomic_int`, so the stop caller and the exiting
  task cannot both decide to free.
- `started` becomes `atomic_bool`; the bind-failure path stores through it.
- `xTaskCreate*` results are checked: on failure the semaphore and handle are unwound
  and `start_dns_server()` returns NULL, which the caller already handles.
- The receive loop distinguishes the `SO_RCVTIMEO` window (a stop-flag poll, with a
  500 ms `SO_RCVTIMEO` requested after bind) from a socket fault, and the socket is
  closed once rather than in the inner loop and again at the tail of the outer loop.

**Compatibility notes**

- `start_dns_server()` / `stop_dns_server()` signatures are unchanged.
- `stop_dns_server()` consumes the handle: callers must clear their own copy of the
  pointer, which the old code did not require (it freed and returned).
- A stop can now block for up to `DNS_STOP_WAIT_MS` instead of returning immediately,
  and can return without freeing when the task has not left its loop; the log says
  which happened. Prompt stops need `CONFIG_LWIP_SO_RCVTIMEO=y`.
- The lifecycle header is new and self-contained (no IDF/FreeRTOS types), so it can be
  unit-tested off-target; the component's CMakeLists needs no change.

**Tests**

Upstream-compatible manual checks on hardware:

- Start the responder, then stop it: expect "DNS responder stopped", no panic, and the
  port free for a later `start_dns_server()` (bind retry succeeds rather than the
  5-attempt failure log).
- Stop while queries are arriving and stop while the responder is idle: both report a
  result (stopped, or the explicit "still inside its socket loop" line) instead of
  hanging the caller.
- Force a failed task create (e.g. a huge stack size) and confirm `start_dns_server()`
  returns NULL and the caller's "did not start" path is taken.

### Verification performed

- Fork host suite: `dns_lifecycle_test` passes (871 checks, 0 failures) and
  `dns_lifecycle_tsan_test` is clean under ThreadSanitizer with
  `setarch $(uname -m) -R`. The test drives the table through start, start-failure,
  stop, stop-again, self-exit, wait timeout and retry, and races a stop caller against
  the exiting task on two threads with the handle heap-allocated, so a release the
  table allowed too early is a real use-after-free for the sanitized target.
- Negative control: restoring the old "free immediately on stop" transition makes the
  same test fail (259 of 871 checks — the table assertions, plus 120 racing runs in
  which no handle is ever released), so the assertions guard the behavior and not the
  refactor.
- Fork firmware builds pass for `pico32`, `tinys3` and `pros3`.
- Not covered off-target: `dns_server.c`'s own compare-exchange wrapper and the lwIP
  socket loop (they need the firmware or QEMU), and the bench board's stop path -
  this fork no longer stops the responder at all, it reboots instead
  (`main/main.cpp`, `ap_off_task`), so no bench evidence for the stop path exists yet.

---

## `rednblkx/HomeKey-ESP32` — compare HTTP Basic credentials in constant time

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/WebServerManager.cpp`, `main/include/BasicAuth.hpp` (new)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L8 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/BasicAuth.hpp` (new)
  - `main/WebServerManager.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(auth): compare HTTP Basic credentials in constant time`

### PR description

**Summary**

`WebServerManager::basicAuth()` ends with `return authReq == m_authDigest;` — a
`std::string` equality comparison that returns early on the first differing byte,
leaking a matching-prefix timing signal for the cached `Basic <base64>` digest.
The request header also has a trailing NUL in its sized string, so comparing the
whole `std::string` is the wrong view of the header value; the comparison should
cover exactly the `hdr_len` bytes returned by the header API.

**Changes**

- Added `main/include/BasicAuth.hpp`, free of ESP-IDF types:
  `basicAuth::authDigestMatches(expected, received, equal)` checks the lengths
  first and calls the supplied constant-time primitive only on equal-length
  non-empty buffers. The server passes `sodium_memcmp` (already linked for
  `randombytes`).
- `WebServerManager::basicAuth()` builds a `std::string_view` over
  `authReq.data(), hdr_len` and compares it with `m_authDigest` through the
  helper. `webAuthEnabled` still defaults to off; this only hardens the enabled
  path.

**Compatibility notes**

- No HTTP or config changes; authentication success/failure behavior is
  unchanged for valid credentials.

**Tests**

Fork-side host regression (not included in this upstream draft):
`basic_auth_test` covers equal, different, prefix, shorter/longer, empty and
embedded-NUL cases plus the length-first/comparator-call contract.

Upstream-compatible manual checks on hardware:

- With `webAuthEnabled: true`, a valid Authorization header still opens the web
  UI/API and a wrong or truncated password is rejected.
- Build all profiles (`pico32`, `tinys3`).

### Verification performed

- Fork host suite: `basic_auth_test` passes (23 checks, 0 failures).
- Fork firmware builds pass for `pico32`, `tinys3` and `pros3`.

---

## `rednblkx/HomeKey-ESP32` — fix GPIO masks, alt-action arming and unchecked task/timer starts

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/HardwareManager.cpp`, `main/include/HardwareManager.hpp`,
  `main/include/HardwarePolicy.hpp` (new)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L9 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/HardwarePolicy.hpp` (new; shared with the L14 draft)
  - `main/HardwareManager.cpp`
  - `main/include/HardwareManager.hpp`
- **Status:** Draft ready, not opened

### PR title

`fix(hardware): clear GPIO interrupts safely and check task/timer creation`

### PR description

**Summary**

- `gpio_ll_clear_intr_status(&GPIO, 1U << pin)` shifts a 32-bit `1U` by a GPIO
  number up to 48 on ESP32-S3 (undefined behavior and the wrong register for
  pins ≥ 32).
- `m_altActionArmed` is a plain `bool` written by the timer task, the initiator
  task and the event task while `triggerAltAction()` reads it from the NFC/HomeKit
  path — a data race.
- `xTaskCreateUniversal()` results for `initiator_task` and `hw_event_task` are
  ignored, `m_initiatorQueue` is not checked, and every
  `esp_timer_start_once()` result is ignored (including the alt-action-init
  timeout, where a failure leaves the action permanently armed).

**Changes**

- Added `main/include/HardwarePolicy.hpp` with `pinBitMask(pin)` returning a
  `uint64_t` bit for 0..63 and 0 outside that range, and a local
  `clearGpioIntrStatus()` helper that calls `gpio_ll_clear_intr_status` for the
  low register and `gpio_ll_clear_intr_status_high` for the high bits.
- `m_altActionArmed` is now `std::atomic<bool>`; `initiator_task()` arms with
  `exchange(true)` so two events cannot both start the timer, and rolls back the
  armed flag/LED if the init timer fails to start; `handleTimer()` and
  `triggerAltAction()` use atomic stores/loads.
- Added `ensureInitiatorTask()` and `startTimerOnce()` helpers: failed task
  creation rolls back the ISR pin claim / logs and disables the initiator input
  instead of stranding a claimed pin with no handler; a failed `hw_event_task`
  creation deletes and clears its queue; failed `esp_timer_start_once()` calls
  log the error (feedback timers, alt action, alt-action init).
- Note for merging: the fork also snapshots config via `ConfigManager`
  (L17 draft) in this file; this patch is independent and applies to the upstream
  `m_miscConfig` reference as-is. The L14 draft adds momentary helpers to the same
  new `HardwarePolicy.hpp`.

**Tests**

Fork-side host regression (not included in this upstream draft):
`hardware_policy_test` pins `pinBitMask` at 0, 1, 31, 32, 33, 47, 48, 63, 64, 65
and 255.

Upstream-compatible manual checks on hardware:

- On an ESP32-S3 board, configure the alt-action init pin above 31 (e.g. 32/33/45
  if free), trigger the ISR and verify the LED/timer/alt-action sequence works and
  disarms; no panic/UB.
- Build all profiles (`pico32`, `tinys3`, `pros3`).

### Verification performed

- Fork host suite: `hardware_policy_test` passes (33 checks including the L14
  momentary table, 0 failures).
- Fork firmware builds pass for `pico32`, `tinys3` and `pros3`.
- Bench trigger on a pin >31 is still pending.

---

## `rednblkx/HomeKey-ESP32` — cap the keypad code buffer at `keypadMaxCodeLength`

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/KeypadManager.cpp`, `main/include/KeypadManager.hpp`,
  `main/include/KeypadEntry.hpp` (new)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L10 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/KeypadEntry.hpp` (new)
  - `main/KeypadManager.cpp`
  - `main/include/KeypadManager.hpp`
- **Status:** Draft ready, not opened

### PR title

`fix(keypad): bound the entered-code buffer by keypadMaxCodeLength`

### PR description

**Summary**

`KeypadManager::handle_key_press()` runs `code_buffer += key` with no bound. The
inactivity timer restarts on every press, so a continuous stream of digits grows
the heap-held `std::string` without limit. The config already has
`keypadMaxCodeLength` (default 16) but the manager never receives/uses it.

**Changes**

- Added `main/include/KeypadEntry.hpp` with a pure `keypad::Entry` state machine:
  configured max length, `setMaxLength()` (truncates/reserves), `append()`
  returning false when full (extra digits ignored, not replacing existing ones),
  `clear()`, `submit()` moving out and clearing the code, `empty()/size()/value()`.
- `KeypadManager` holds `keypad::Entry code_entry{16}` instead of
  `std::string code_buffer`; `begin()` calls
  `code_entry.setMaxLength(config.keypadMaxCodeLength)`; `end()`/`clear_buffer()`
  use `code_entry.clear()`; Enter uses `submit()` (emits only non-empty codes and
  clears), digits use `append()` and log a warning when the buffer is full.
- Coordination: the M7 draft also edits `KeypadManager.cpp/.hpp` (GPIO lease
  storage); the changes are independent and touch different lines/members. Keep
  both when applying.

**Tests**

Fork-side host regression (not included in this upstream draft):
`keypad_entry_test` pins caps at 4/16, Enter emitting exactly the buffered code,
clear resetting, and digits after the cap not growing/replacing the buffer.

Upstream-compatible manual checks on hardware:

- With a wired keypad, enter a code at `keypadMaxCodeLength`, press `#`, verify the
  expected code is delivered; continue pressing digits past the max and verify the
  buffer does not grow/replace the first digits and heap stays stable.
- Build all profiles (`pico32`, `tinys3`, `pros3`).

### Verification performed

- Fork host suite: `keypad_entry_test` passes (31 checks, 0 failures);
  `keypad_lease_test` still passes (66 checks).
- Fork firmware builds pass for `pico32`, `tinys3` and `pros3`.
- Long-sequence heap check on hardware is still pending.

---

## `rednblkx/HomeKey-ESP32` — validate msgpack field types when loading access codes

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/AccessCodeManager.cpp`, `main/include/AccessCodeCodec.hpp` (new)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L11 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/AccessCodeCodec.hpp` (new)
  - `main/AccessCodeManager.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(access-codes): validate msgpack field types before reading unions`

### PR description

**Summary**

`AccessCodeManager::init()` only checks that each entry is a 4-element array,
then reads `f[0].via.u64`, `f[1].via.str.ptr/size`, `f[2].via.u64` and
`f[3].via.u64` without checking each object's type. A corrupt/legacy NVS blob can
make a non-string union member look like a string pointer/size (or read the wrong
union member) instead of being rejected.

**Changes**

- Added `main/include/AccessCodeCodec.hpp` with a pure
  `accesscodes::decodeAccessCodes(const uint8_t*, size_t)` decoder:
  - rejects empty/un-unpackable blobs and non-array top levels;
  - caps entries at 256 and strings at 255 bytes;
  - requires each entry to be a 4-element array and each field to have the
    expected type/bounds: id `POSITIVE_INTEGER` ≤ 0xFFFF, code `STR` with a
    non-null pointer when non-empty, flags/status `POSITIVE_INTEGER` ≤ 0xFF;
  - skips malformed entries (sets `dropped_entries`) while loading valid ones.
- `AccessCodeManager::init()` delegates to the decoder, logs invalid blobs as
  before and warns when malformed entries were dropped, then loads the valid
  codes into the table.
- Dependency note: the fork header includes `AccessCodeTable.hpp` for the
  `AccessCode` struct (introduced by the M5/M9 draft). Applying this standalone
  on upstream `main` can include the existing `AccessCode` from
  `AccessCodeManager.hpp` (or apply after M5/M9).

**Tests**

Fork-side host regression (not included in this upstream draft):
`access_code_codec_test` covers valid round-trips, wrong entry/array shapes,
non-string code, wrong/overflowing numeric fields, negative values, oversized
strings, truncated/non-array/empty/garbage blobs and the 256-entry cap;
`access_code_manager_test` also writes malformed blobs into NVS and verifies
`init()` plus subsequent add still work.

Upstream-compatible manual checks: boot with an existing valid access-code list
and confirm codes still work; optionally corrupt the NVS blob in a spare build
and verify no crash and a fresh list can be added. Build all profiles
(`pico32`, `tinys3`, `pros3`).

### Verification performed

- Fork host suite: `access_code_codec_test` passes (41 checks, 0 failures) and
  `access_code_manager_test` passes (80 checks, 0 failures).
- Fork firmware builds pass for `pico32`, `tinys3` and `pros3`.

---

## `rednblkx/HomeKey-ESP32` — reject oversized app events instead of truncating them

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/app_event_loop.cpp`, `main/include/AppEventPayload.hpp` (new)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L12 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/AppEventPayload.hpp` (new)
  - `main/app_event_loop.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(events): reject app event payloads larger than 256 bytes`

### PR description

**Summary**

`AppEventLoop::publish()` silently truncates payloads over 256 B:

```cpp
if (size > MAX_PAYLOAD) {
    ESP_LOGW(TAG, "Payload too large (%zu), truncating", size);
    size = MAX_PAYLOAD;
}
```

The truncated bytes are still posted, so a subscriber deserializes a cut-off
alpaca/JSON body and fails far from the real cause.

**Changes**

- Added `main/include/AppEventPayload.hpp` with `app_event_payload::pack(data,
  size, out, capacity, &outLength)`: rejects `size > 256` with
  `ESP_ERR_INVALID_SIZE` before writing/output length, rejects missing
  buffers/capacity too small/null data with non-zero size with
  `ESP_ERR_INVALID_ARG`, writes the `uint16_t` host-order length prefix and exact
  payload, and reports the packed size.
- `AppEventLoop::publish()` uses the packer; on failure it logs `ESP_LOGE` with
  the payload size and event id and returns the error without posting anything.
  Normal payloads ≤256 bytes keep the exact wire format and `ESP_OK` result.
- Current tree payloads all fit (largest is a small config/keypad/NFC struct);
  callers that ignore the return value simply no longer enqueue truncated data.

**Tests**

Fork-side host regression (not included in this upstream draft):
`app_event_payload_test` covers 0/1/256/257-byte boundaries, output untouched on
rejection, capacity off-by-one, null data/size and overflow-size inputs.

Upstream-compatible manual check on hardware: normal keypad/NFC/lock/MQTT events
still arrive and deserialize; an oversized debug publish returns
`ESP_ERR_INVALID_SIZE` and no subscriber sees truncated bytes. Build all profiles
(`pico32`, `tinys3`, `pros3`).

### Verification performed

- Fork host suite: `app_event_payload_test` passes (27 checks, 0 failures).
- Fork firmware builds pass for `pico32`, `tinys3` and `pros3`.

---

## `rednblkx/HomeKey-ESP32` — bound the HomeKey profile step loop and remove `goto`

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/NfcManager.cpp`, `main/include/EqivaFlow.hpp` (new)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L13 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/EqivaFlow.hpp` (new)
  - `main/NfcManager.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(nfc): bound the HomeKey auth step loop and remove the goto in initializeReader`

### PR description

**Summary**

`NfcManager::handleHomeKeyAuth()` runs:

```cpp
while (state != ddk::FlowState::Done && state != ddk::FlowState::Failed) {
    state = profile.step(session, state);
}
```

with no iteration cap: a profile that keeps returning a non-terminal state hangs
the NFC polling task (watchdog or a dead reader path). Separately,
`initializeReader()` uses a backwards `goto err` label inside an `if` branch,
which reads like a bug even though it works.

**Changes**

- Added `main/include/EqivaFlow.hpp` with `nfcflow::runFlowBounded(profile,
  session, maxSteps)` returning `Done`/`Failed`/`StepLimit`. It starts at
  `Selected`, calls `profile.step()` at most `maxSteps` times and stops as soon
  as the state is Done/Failed.
- `NfcManager::runAuth()` calls it with a 32-step cap; on `StepLimit` it logs an
  error, calls `profile.control_flow(session, 0x00, 0x00)` to send the failure
  control flow, and returns. Existing Done/Failed finalize behavior is unchanged.
- `initializeReader()` replaces `goto err` with straightforward early returns
  after `init()` and `beginDiscovery()` failures.

**Tests**

Fork-side host regression (not included in this upstream draft):
`eqiva_flow_test` drives fake profiles for Done after N steps, Immediate Done,
Failed at first/later step, a profile stuck returning Selected (stops at exactly
the cap; zero cap doesn't call step), exact-boundary completion, and failure
control-flow cleanup on StepLimit.

Upstream-compatible manual check on hardware: normal HomeKey tap still
authenticates; a forced non-terminal profile (debug build) aborts after the cap
with failure control-flow/reader continuing to poll. Build all profiles
(`pico32`, `tinys3`, `pros3`).

### Verification performed

- Fork host suite: `eqiva_flow_test` passes (21 checks, 0 failures).
- Fork firmware builds pass for `pico32`, `tinys3` and `pros3`.

---

## `rednblkx/HomeKey-ESP32` — replace the momentary-source sentinel-by-OR

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/LockManager.cpp`, `main/include/HardwarePolicy.hpp`
  (new, shared with the L9 draft)
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** L14 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/HardwarePolicy.hpp` (new or extend the L9 draft's header)
  - `main/LockManager.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(lock): check the unset action-pin sentinel explicitly`

### PR description

**Summary**

`LockManager::startMomentaryTimerIfNeeded()` decides whether a momentary
re-lock source is configured with:

```cpp
uint8_t momentarySources = (((m_actionsConfig.gpioActionMomentaryEnabled |
                              m_actionsConfig.gpioActionPin) == 255) &
                            !m_actionsConfig.hkDumbSwitchMode)
                               ? 0
                               : m_actionsConfig.gpioActionMomentaryEnabled;
```

OR-ing the pin and flags to test for the 255 sentinel collides with any
configured pin 252–255 whose flag bits happen to fill the missing bits, silently
disabling the momentary timer. Sentinel arithmetic should check the pin itself.

**Changes**

- Added helpers to `main/include/HardwarePolicy.hpp`:
  - `momentarySourcesFor(gpioActionPin, momentaryEnabled, allowWithoutPin = false)`
    returns 0 when the pin is 255 and `allowWithoutPin` is off, otherwise masks
    `momentaryEnabled` to the two defined source bits (`0x03`);
  - `momentaryActiveForSource(pin, enabled, sourceMask, allowWithoutPin = false)`
    combines the source mask check.
- `LockManager::startMomentaryTimerIfNeeded()` calls the helper instead of the
  OR expression. Upstream's `hkDumbSwitchMode` override is preserved by passing
  it as the fourth/third argument (`allowWithoutPin`); the fork (where that
  override was intentionally removed) leaves it default false.
- Coordination: shares the new `HardwarePolicy.hpp` with the L9 draft; either
  draft can create it and the other adds its helpers.

**Tests**

Fork-side host regression (not included in this upstream draft):
`hardware_policy_test` covers pin 255 with flags 0/1/2/3 → 0, pin 252 + flags 3
→ 3 (the old collision), pin 0 + flags 0 → 0, configured pins with flags 1/2/3,
unknown high flag bits masked, and per-source active checks.

Upstream-compatible manual check on hardware: with a configured GPIO action pin
and momentary sources enabled, verify HomeKit/HomeKey unlock pulses the pin and
re-locks after the timeout; with no action pin (255), no momentary timer starts.
Build all profiles (`pico32`, `tinys3`, `pros3`).

### Verification performed

- Fork host suite: `hardware_policy_test` passes (33 checks, 0 failures).
- Fork firmware builds pass for `pico32`, `tinys3` and `pros3`.

---

## `rednblkx/HomeKey-ESP32` — initialize HomeKit characteristic pointers and guard early events

- **Project / repo:** `rednblkx/HomeKey-ESP32`
- **Local path:** `main/HomeKitLock.cpp`, `main/include/HomeKitLock.hpp`
- **Base commit:** `e73fbe9915b75b5b7596dd6a00bcb44eea7b6793`
- **Related finding:** M1 in `CODE_REVIEW.md` / `CODE_REVIEW_FIX_PLAN.md`
- **Files changed:**
  - `main/include/HomeKitLock.hpp`
  - `main/HomeKitLock.cpp`
- **Status:** Draft ready, not opened

### PR title

`fix(homekit): initialize characteristic pointers and guard pre-service events`

### PR description

**Summary**

The four raw `SpanCharacteristic*` members (`m_lockCurrentState`,
`m_lockTargetState`, `m_statusLowBattery`, `m_batteryLevel`) in `HomeKitLock` have
no initializers and stay indeterminate until the service constructors run inside
`homeSpan.begin()`. Two paths read them before that:

- The `LOCK_STATE_CHANGED` subscriber is registered at the top of `begin()`
  (~85 lines before `homeSpan.begin()`) and unconditionally logs
  `m_lockTargetState->getVal()`.
- The `BTR_PROP_CHANGED` subscriber tests `if (m_statusLowBattery)` /
  `if (m_batteryLevel)`: testing an uninitialized pointer is UB, and with
  `proxBatEnabled:false` those members are never assigned at all, so an MQTT
  battery command or serial `N`/`B` command can dereference garbage.

Initializing the pointers to `nullptr` fixes the tests, but then the early
`updateLockState()` path and the unconditional log must also tolerate null.

**Changes**

- Initialize all four `SpanCharacteristic*` members to `= nullptr` in
  `main/include/HomeKitLock.hpp`.
- Guard the `LOCK_STATE_CHANGED` log: log the target state when
  `m_lockTargetState` exists, otherwise log that the event arrived before
  HomeKit services are ready.
- Guard the `m_lockCurrentState` / `m_lockTargetState` dereferences in
  `updateLockState()` with null checks, matching the existing null checks in
  `updateBatteryStatus()` and the debug `N`/`B` commands.

**Tests**

Fork-side verification (no host unit needed for pointer initializers; the bench
path is the regression guard): with `proxBatEnabled:false`, boot and send the
MQTT battery command plus serial `N`/`B`; expect "Battery service is disabled"
and no panic; `/debug/watch` reset reason stays stable. Build all profiles.

### Verification performed

- Fork firmware builds pass for `pico32`, `tinys3` and `pros3`.
- Bench battery path with `proxBatEnabled:false` has not been run yet.
