# EQIVA door reliability plan

**Goal:** an explicit unlock reaches the bolt or visibly fails. “Secured” requires a fresh lock-reported `Locked` position. A queue receipt, successful BLE write, motor sound or cached state proves neither.

## Baseline · 2026-12-05 · `d991960`

- TinyS3, 8 MB (`sdkconfig.defaults.tinys3`, `with_ota_8mb.csv`): real registration, authenticated reads and normal reboot tested. [BENCH 35–37](BENCH.md) records MQTT **lock** and a mechanical key turn. Remote **unlock** and Apple Home actuation still need a witnessed run on the build being qualified. Lock firmware versions are unrecorded.
- 246 host checks and 72 web checks pass. Neither suite exercises the FreeRTOS queue or NVS power loss. [BUILD_RECORD.md](BUILD_RECORD.md) records the separate classic ESP32 app and CI web-image size failures.

## Work in priority order — all open

### 1U · Do not lose an accepted request

`EqivaController::enqueueReconcile()` sends the job before publishing its sequence; `fresh()` can reject it on wakeup. Concurrent producers can also claim the same sequence. Serialize admission, sequence assignment and the worker's freshness check. A full queue must refuse the new request without superseding the last accepted one. Propagate refusal to the originating interface; HomeKit must not acknowledge a write that can only be dropped downstream.

**Pass:** force immediate worker wakeup, simultaneous HTTP/HomeKit or MQTT submissions, a full queue and a request during a poll. Track each accepted request to a result: verified, failed, explicitly superseded or expired (120 s); no silent drops. An older in-flight result may update observed position but must not clear the newer target. Never replay a queued unlock after reboot.

### 2U · Decide whether to actuate at the lock

For a registered EQIVA lock, bypass the cached-equality return in `LockManager::setTargetState()` for explicit requests. Route HomeKit, MQTT, web and enabled NFC intents through the same BLE read/decide path. Preserve existing behaviour for GPIO-only locks. Skip a write only when `motion::alreadyAtTarget()` matches a fresh authenticated read in that session. If the first read is `Moving`, wait for a resting read within the request deadline; do not silently finish an unsent request.

**Pass:** with polling off, turn the key between reads so the cache agrees with the request and the bolt does not. Test **both directions**: exactly one motor command when needed; no write when the fresh read already matches. `Opened` alone cannot skip unlock. After a possibly delivered write, follow up with reads; do not blindly repeat the command.

### 3H · Recover the credential the lock actually assigned

In the BLE runner, `CONNECTION_INFO` supplies the user ID before `PAIRING_REQUEST`. Persist the address, candidate key and assigned ID together **before sending that request**; if persistence fails, stop. Recover a pending attempt with a fresh authenticated status read for that specific candidate. Never confirm placeholder ID `255`. Keep legacy confirmed records usable; report legacy pending records without a usable ID as unresolved rather than guessing or automatically pairing again.

**Pass:** interrupt before sending, after the lock accepts but before its reply, and before local confirmation. Reload NVS after each interruption. An accepted candidate must authenticate at the assigned ID without consuming another lock slot; an unsuccessful attempt must leave any previously working registration usable.

### 4H · Never erase the last durable credential during replacement

`EqivaStore::compactLocked()` currently erases the source even if the destination write failed. Keep the last confirmed record until its replacement and selection metadata are durable. Check write, commit and erase results; after any failure RAM and a reboot must agree on which credential is usable.

Include two review findings here because they can cost access to the door: serialize **forget** with credential use/replacement, and reject duplicate pairing from **queue admission** through completion. Pair jobs already run serially; the duplicate risk is a second lock slot, not a simultaneous key overwrite. Bind completion/discard to the address **and attempt**, never a mutable slot index. An intentional re-registration needs explicit server-side confirmation.

**Pass:** inject NVS failures and simulated reboots at every copy, selection and erase boundary, including replacement among multiple records. After reload, either the old or the verified replacement works for the right lock. Race pair/forget and duplicate submissions: no false success, stale commit, wrong-door key or second registration.

### 5H · Publish the measured bolt position to HomeKit and MQTT

For a measured lock, remove optimistic **current** state from the dummy-switch, GPIO, MQTT override and boot/restore paths. Keep target and current separate. Start current as unknown until read. If a motor write may have happened, its **pre-write** read is not evidence of where it ended. Seek a bounded post-write read; if unresolved, clear the pending operation and report unknown rather than announcing success. Keep last-known position and its original age in diagnostics. An MQTT reconnect must not turn stale retained state into a fresh confirmation.

**Pass:** record HomeKit current/target and MQTT state through boot, a delayed motor start, no movement, wrong end position, disconnect after write and broker reconnect. Neither surface may say “secured” from intent alone, even momentarily. A successful lock needs a terminal `Locked` report; an ambiguous outcome must stay distinguishable from success. Qualify 5H with 1U/2U before relying on remote locking.

## Door acceptance

1. Run the new queue, state and storage fault tests off-door. Use a disposable store or spare board for destructive cases, not the only working registration.
2. With the door open, key in hand and `autoActuation:false`, run [FIELD.md](FIELD.md) on the TinyS3. Witness physical lock **and** unlock via Apple Home (including over the home hub) and MQTT; use HTTP as the baseline. For unlock, verify the door can actually be opened. For lock, verify bolt extension independently of the displays.
3. Repeat with a stale cache, opposite requests during a poll, the vendor app holding the BLE connection, and a lost reply. Verify the newest live request gets a verdict, boot does not move the bolt, and the next explicit unlock works once the link returns. Record build, lock firmware, source, physical result, terminal read and both displays in [BENCH.md](BENCH.md). A timeout or missing observation is not a pass.

## Lower priority

- **Delivery:** add TinyS3 firmware + filesystem and both host suites to CI. Classic 4 MB app is 37,824 B over its slot; the 164,838 B compressed UI independently exceeds CI's 131,072 B filesystem. Resolve before shipping those artifacts. Changing partition layouts requires a cable reflash.
- **Maintenance:** build identity/lockfile drift, web type errors, general BLE runner coverage, OTA filesystem sizing, wiki and submodule cleanup. The focused regression tests above belong with their fixes.
- **Other bench work:** NFC with a reader, AP-only pairing, held-link and battery comparisons, 100-session soak and multi-lock firmware differences. Keep protocol uncertainties in [PROTOCOL_NOTES.md](PROTOCOL_NOTES.md).
- **Deferred by owner:** web/AP authentication. Flash encryption is a separate storage decision.
