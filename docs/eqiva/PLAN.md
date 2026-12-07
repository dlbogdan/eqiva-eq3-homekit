# EQIVA door reliability plan

**Goal:** an explicit unlock reaches the bolt or visibly fails. “Secured” requires a fresh lock-reported `Locked` position. A queue receipt, successful BLE write, motor sound or cached state proves neither.

## Baseline · 2026-12-05 · `d991960`

- TinyS3, 8 MB (`sdkconfig.defaults.tinys3`, `with_ota_8mb.csv`): real registration, authenticated reads and normal reboot tested. [BENCH 35–37](BENCH.md) records MQTT **lock** and a mechanical key turn. Remote **unlock** and Apple Home actuation still need a witnessed run on the build being qualified. Lock firmware versions are unrecorded.
- 246 host checks and 72 web checks pass. Neither suite exercises the FreeRTOS queue or NVS power loss. [BUILD_RECORD.md](BUILD_RECORD.md) records the separate classic ESP32 app and CI web-image size failures.

## Work in priority order

### 1U · Do not lose an accepted request

**Implemented; checked off-door.** Admission, sequence assignment and the worker's freshness check share a mutex. HomeKit returns the admission result, HTTP returns a boot-scoped `requestSeq` or 503, and MQTT reports refusal on `<base>/eqiva/request`. Accepted IDs and terminal verdicts are logged; `/eqiva/status` exposes `bootId`, `requestSeq`, `lastFinishedRequest` and `lastRequestVerdict`. The bench script matches the receipt and fails visibly if it misses the verdict.

**Pass:** force immediate worker wakeup, simultaneous HTTP/HomeKit or MQTT submissions, a full queue and a request during a poll. Track each accepted request to a result: verified, failed, explicitly superseded or expired (120 s); no silent drops. An older in-flight result may update observed position but must not clear the newer target. Never replay a queued unlock after reboot.

**Evidence:** `test/freertos` passed on ESP32-S3 QEMU with ESP-IDF 5.5.5: a higher-priority consumer woke inside `xQueueSend`, a full queue preserved the accepted request, and reset discarded a queued unlock. The host suite checks competing producers, stale poll and command results, and the 120 s deadline across uptime wrap. The TinyS3 app builds; concurrent requests through live HomeKit/MQTT/HTTP clients and physical actuation still need a witnessed run.

**Seen at the door, 2026-12-05 (BENCH 40), and it is the failure this item exists to prevent:** after a battery change, presses from Home app and HTTP produced `Request #2: superseded` and three requests that ended `expired` at the 120 s deadline, because the session in front of them spent 60-67 s watching a bolt that never moved. Nothing was silently dropped, so the machinery did its job; the cost of one unresolved request is what made the door look dead. A reboot cleared it, which is also what the owner experienced. Not measured: a full queue refusing a press - `jobQueueBacklog` is now reported on `/eqiva/status` so this becomes observable.

### 2U · Decide whether to actuate at the lock

**Implemented; checked off-door.** An explicit request is admitted at the BLE layer and never passes the cached-equality return in `LockManager::setTargetState()`: for a registered lock that return is bypassed for the HomeKit, MQTT and NFC sources, and it remains the whole behaviour for GPIO-only locks. A HomeKey tap is no longer gated on `hkGpioControlledState` - that says whether a GPIO follows the lock state, not whether the bolt is asked to move - and the state-only "dumb switch" mode that could put an unconfirmed position in front of HomeKit has since been removed from this fork outright (see 5H). The only thing that may skip a write is `motion::alreadyAtTarget()` against a read taken inside the same authenticated session; that session now says when it did (`writeSkippedForRead`), and `/eqiva/status` counts `commandsSent` and `writesSkipped` since boot, so "exactly one motor command" and "no write" are numbers a bench run asserts instead of ears it trusts. When the first read says `Moving` the request is not finished: `eqivaPolicy::nextStep` chooses between a read - a command may already have reached the lock, so the bolt is watched, never asked twice - and a re-decide in a fresh session carrying the **same** request, inside its original deadline and its original follow-up budget. A re-decide marks nothing as awaiting a read, so a poll that lands in that window cannot retire a request nobody ever wrote.

**Pass:** with polling off, turn the key between reads so the cache agrees with the request and the bolt does not. Test **both directions**: exactly one motor command when needed; no write when the fresh read already matches. `Opened` alone cannot skip unlock. After a possibly delivered write, follow up with reads; do not blindly repeat the command.

**Evidence:** `testBoltFollowUpPolicy` pins the re-decide/read/stop table to those rules (host suite **291 checks / 0 failures**, 21 of them this policy); putting the old always-read behaviour back fails 3 of them. The `Opened` case was already pinned in check 32. `/eqiva/status` and the MQTT diagnostics now carry `counters.commandsSent`, `counters.writesSkipped`, `lastJob.writeSkipped` and `followUpDecides`; `request-eq3.sh decide` asks the board for the position it just read and fails unless `commandsSent` is flat while `writesSkipped` moves, and `act-eq3.sh` prints which of the two happened on every request. TinyS3 `app` builds against all of it. **Not measured:** any of it at the bolt - whether a re-decide actually commands a bolt that has come to rest, how long after the `Moving` read that happens, and what Apple Home and Home Assistant show while the request is still open.

**Measured at the door, 2026-12-05 (BENCH 40), against both rules of this item.** After a battery change the lock answered every read with position `Unknown` (`75:01:00:00`) for over 20 minutes and reported `STATUS_CHANGED` twice in all. `motion::alreadyAtTarget(cmd, Unknown)` is false, so a session that cannot see the bolt writes a `COMMAND` anyway: 8 of them were logged (`COMMAND LOCK sent from UNKNOWN` x4, `COMMAND UNLOCK sent from UNKNOWN` x4), in both directions, one person's presses apart - the opposite-command case the pass criteria forbid. And `reported == Unknown → KeepWaiting` hands the decision to the deadline, so each such session held the single worker for `actionMs` 60 s (331-339 STATUS_REQUEST round trips, `pollSliceMs` being only a silence timeout). **Resolved the same morning, from the owner's observation at the door:** the lock
names no position after a battery change until the bolt has travelled **both**
directions, and once it has, both directions verify - `locked` (`close/ok lock=3`)
and `unlocked` (`75:01:0A:00`, `motion=1`) both ended `verdict=verified`, with no key
turn needed. Before that point the log shape was consistent: each `LOCK` reported
`Moving` for about 2 s and never a terminal position, each `UNLOCK` reported no
motion at all (per-session `positions this session: unknown=… moving=…` counts).
So `Unknown` after a cell swap is calibration pending, and [FIELD.md](FIELD.md) now
says to run one `l` then one `u` and expect the first outcome to end unresolved.
**Open, not changed:** what the pending window costs - treat a streak of `Unknown` as
its own outcome that ends the session early, space the polls, and refuse to write an
opposite `COMMAND` while one for the same bolt is in flight. One press currently
holds the worker for the full 60 s and may be followed by up to six re-decides: the
alternating run above produced six 60 s command sessions inside nine minutes.

**Reversed the same day, on the owner's instruction: the command goes out before anything is read.** `sendCommandAndWatch` no longer asks where the bolt is before writing it. That question was the only thing standing between a press and the motor: `messageMs` is 6 s per attempt, twice, paid in full whenever the lock does not answer, and a session that gets no answer then fails into a re-decide 5 s later in a fresh connection - measured cost ~20-25 s to the bolt, against ~0.1-0.3 s when the lock does answer. What is given up: nothing may skip a write, so a request for the position the bolt already holds costs a real `COMMAND` and a possible redundant motion; the "do not fight a bolt already travelling" guard is gone; `counters.writesSkipped` is expected to stay at 0 and is kept only as the place a future skip decision would report through; `eqivaPolicy::Next::Reconcile` now applies only to a session that never reached the write. What is **not** given up: the verdict. The session still watches for the position the command was meant to produce and only a report naming it settles the request as `verified` - with no pre-write read, `motion::observe` runs at `before = Unknown`, which keeps an unchanged bolt a `never-moved` rather than evidence of success. The pass criterion "no write when the fresh read already matches" is withdrawn; `request-eq3.sh decide` now asserts the opposite - exactly one `COMMAND`, `writesSkipped` flat - and moved behind `--bolt-ok`, because it moves the bolt. See BENCH 41. **Not measured:** press-to-motor before and after, which is the whole point of the change.

### 3H · Recover the credential the lock actually assigned

In the BLE runner, `CONNECTION_INFO` supplies the user ID before `PAIRING_REQUEST`. Persist the address, candidate key and assigned ID together **before sending that request**; if persistence fails, stop. Recover a pending attempt with a fresh authenticated status read for that specific candidate. Never confirm placeholder ID `255`. Keep legacy confirmed records usable; report legacy pending records without a usable ID as unresolved rather than guessing or automatically pairing again.

**Pass:** interrupt before sending, after the lock accepts but before its reply, and before local confirmation. Reload NVS after each interruption. An accepted candidate must authenticate at the assigned ID without consuming another lock slot; an unsuccessful attempt must leave any previously working registration usable.

### 4H · Never erase the last durable credential during replacement

`EqivaStore::compactLocked()` currently erases the source even if the destination write failed. Keep the last confirmed record until its replacement and selection metadata are durable. Check write, commit and erase results; after any failure RAM and a reboot must agree on which credential is usable.

Include two review findings here because they can cost access to the door: serialize **forget** with credential use/replacement, and reject duplicate pairing from **queue admission** through completion. Pair jobs already run serially; the duplicate risk is a second lock slot, not a simultaneous key overwrite. Bind completion/discard to the address **and attempt**, never a mutable slot index. An intentional re-registration needs explicit server-side confirmation.

**Pass:** inject NVS failures and simulated reboots at every copy, selection and erase boundary, including replacement among multiple records. After reload, either the old or the verified replacement works for the right lock. Race pair/forget and duplicate submissions: no false success, stale commit, wrong-door key or second registration.

### 5H · Publish the measured bolt position to HomeKit and MQTT

For a measured lock, remove optimistic **current** state from the GPIO, MQTT override and boot/restore paths. (The fourth of the four paths upstream named - the "dumb switch" state façade, `hkDumbSwitchMode` - was deleted from this fork on 2026-12-05 rather than narrowed: it only exists on boards with no bolt, and this fork's boards read the bolt. See BENCH 39.) Keep target and current separate. Start current as unknown until read. If a motor write may have happened, its **pre-write** read is not evidence of where it ended. Seek a bounded post-write read; if unresolved, clear the pending operation and report unknown rather than announcing success. Keep last-known position and its original age in diagnostics. An MQTT reconnect must not turn stale retained state into a fresh confirmation.

**Pass:** record HomeKit current/target and MQTT state through boot, a delayed motor start, no movement, wrong end position, disconnect after write and broker reconnect. Neither surface may say “secured” from intent alone, even momentarily. A successful lock needs a terminal `Locked` report; an ambiguous outcome must stay distinguishable from success. Qualify 5H with 1U/2U before relying on remote locking.

## Door acceptance

1. Run the new queue, state and storage fault tests off-door. Use a disposable store or spare board for destructive cases, not the only working registration.
2. With the door open, key in hand and `autoActuation:false`, run [FIELD.md](FIELD.md) on the TinyS3. Witness physical lock **and** unlock via Apple Home (including over the home hub) and MQTT; use HTTP as the baseline. For unlock, verify the door can actually be opened. For lock, verify bolt extension independently of the displays.
3. Repeat with a stale cache, opposite requests during a poll, the vendor app holding the BLE connection, and a lost reply. Verify the newest live request gets a verdict, boot does not move the bolt, and the next explicit unlock works once the link returns. For the write decision do the arithmetic, not the listening: `request-eq3.sh decide` (asks for the position the lock just read - `commandsSent` flat, `writesSkipped` +1, no motor sound) and `one <l|u>` with a witness (the opposite position - `commandsSent` +1, exactly one movement). Record build, lock firmware, source, physical result, terminal read and both displays in [BENCH.md](BENCH.md). A timeout or missing observation is not a pass.

## Lower priority

- **Delivery:** add TinyS3 firmware + filesystem and both host suites to CI. Classic 4 MB app is 37,824 B over its slot; the 164,838 B compressed UI independently exceeds CI's 131,072 B filesystem. Resolve before shipping those artifacts. Changing partition layouts requires a cable reflash.
- **Maintenance:** build identity/lockfile drift, web type errors, general BLE runner coverage, OTA filesystem sizing, wiki and submodule cleanup. The focused regression tests above belong with their fixes.
- **Other bench work:** NFC with a reader, AP-only pairing, held-link and battery comparisons, 100-session soak and multi-lock firmware differences. Keep protocol uncertainties in [PROTOCOL_NOTES.md](PROTOCOL_NOTES.md).
- **Deferred by owner:** web/AP authentication. Flash encryption is a separate storage decision.
