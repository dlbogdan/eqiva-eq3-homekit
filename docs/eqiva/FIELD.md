# At the door: TinyS3 + eQ-3

Test from the inside with the door open and the mechanical key available. Check the **bolt itself**. A motor sound, `queued:true`, or a Home tile changing colour is not confirmation. The lock reports bolt position; it does not prove that the door leaf is closed.

## Start with a read

From the repository root, on the board's network:

```sh
./scripts/status-eq3.sh     # board snapshot; does not ask the lock
./scripts/act-eq3.sh s      # request a new BLE status read
```

Set `EQ3_HOST` to the board's address if discovery misses it. Check the lock address and user ID. On a working installation, **keep the existing registration**. A status read needs neither the Key Card nor pairing mode. Opening the serial console can reset the board; start any capture before the test.

Leave `autoActuation:false` for these checks. Boot and the internal re-lock timer should trigger reads only. An explicit HomeKit, MQTT, web or enabled HomeKey request can still move the bolt. The vendor lock's own auto-lock is a separate setting.

## Pair only when provisioning

1. If Wi-Fi is unset, join the board's `HK_…` network, save the home Wi-Fi details and tap **Continue to main setup**. Safari finishes the handoff and opens the board at its LAN address. If setup cannot get a LAN address, the AP stays up.
2. Open `/eqiva` in Safari. Scan the Key Card with the camera or paste the full QR payload; the short printed serial is insufficient. Verify the displayed lock address. For an AP-only setup the page is at `http://192.168.4.1/eqiva`; camera capture worked there, but completed BLE registration on the AP is unverified.
3. Hold the lock's open button for about five seconds until it signals pairing mode, then select **Register** once. Alternatively, copy the full payload and run `./scripts/pair-eq3.sh` from the Mac. The script waits up to 180 seconds by default.
4. Once confirmed, run `./scripts/act-eq3.sh s`. After a normal reboot, check that the same address and ID still authenticate with another fresh read. The vendor app may list the user without a name.

**If pairing times out or is pending:** read status; do not repeat registration or choose **Reset Lock** as a retry. The lock may already have allocated the slot. Current firmware can retain a pending key without its assigned ID. If the read fails, preserve the record and note the ID, stage and error. Reset Lock removes the board's credentials, not the user on the lock.

## After a battery change, expect the first commands to look like failures

The lock reports `unknown` (`statusRaw 75:01:00:00`) for as long as it has not moved
since the cells went back in. That is the lock's own behaviour, not a defect here -
and measured on 2026-12-05 it does not clear on its own, however many reads are
taken. **It clears once the bolt has travelled both directions**, lock *and* unlock.
Owner's observation at the door, and the capture agrees: after a cell change the
`LOCK` commands each reported `Moving` for about 2 s (7-10 consecutive reads) and
then went back to `Unknown` with no terminal position, the `UNLOCK` commands
reported no motion at all, and the position stayed `Unknown` for over 20 minutes.
Once one travel in each direction had happened, named positions appeared
(`75:01:0A:00` = unlocked, then locked) and requests ended `verdict=verified`.

So after a cell swap: run **one** `./scripts/act-eq3.sh l`, let it finish, then
**one** `u`, and expect the first of them to end `command/timeout` or
`command/actuation-failed` with `lockStatus` still `unknown`. That is the lock
learning its ends, not a broken path. Do not press again meanwhile: a session that
cannot name the bolt holds the single worker for the full 60 s watch, a new press
supersedes the request in front of it, and up to six follow-up re-decides can stack
behind it - which is what made the door look dead on 2026-12-05 (BENCH 40). Watch
the bolt, not the app: while the request is open HomeKit shows the *intent*
(`locking…`) because the current position is `unknown` and the target is `locked`.

The board names this itself now: `calibrationNeeded` with a `calibrationReason`
(`position-lost` when it watched a known position go, `unknown-reads` when it never had
one) on `/eqiva/status` and in the MQTT diagnostics, and a **calibration needed** badge
on the bolt card with the sequence above on it. `scripts/status-eq3.sh -w` shows
`calib=YES(reason)`. The badge deliberately does not disable Lock/Unlock: running that
pair is what clears it.

## "Not found" has two shapes, and only one of them is the lock

`scan/peer-not-found` now means the board **listened for the whole scan budget** and the lock did
not answer — which is normal for a few seconds after every session, because the lock stops
advertising after a connection. Wait, then retry once. The honest version of that line reads
`not seen within 10000 ms over 9 scan passes`.

`scan/radio-unavailable` means the board's own Bluetooth layer refused to start the scan, so the
lock was never asked anything. That is our fault, not the lock's, and since 2026-12-06 the board
waits for its radio to settle and tries up to four times inside one session before reporting it
(BENCH 41). If it does repeat, the line to copy is `scan pass N refused: gap-busy (15), gap
settled`, plus `positions this session:`.

## Check both directions

Start with the bolt extended. Run each command separately and watch the bolt before continuing:

```sh
./scripts/act-eq3.sh u      # verify physical retraction
./scripts/act-eq3.sh l      # verify physical extension
```

Repeat through the actual controls you rely on: Apple Home and, if enabled, MQTT/Home Assistant. The script uses HTTP and bypasses `LockManager::setTargetState`; an HTTP pass cannot close a HomeKit or MQTT test. Use one requester at a time for baseline runs: the script matches jobs by trigger and counter, not a unique request ID.

| Observation | Interpretation |
|---|---|
| Fresh read already at target, `cmd=false` | Expected no-op. `cmd=false` alone does not explain why no command was sent. |
| `cmd=true`, no motion report | A command was written. Motion may have been missed; check the terminal read and physical bolt. |
| `Moving`, timeout, disconnect or no terminal read | Outcome unresolved. Request a **read**, not another motor write. |
| Terminal `Locked` / `Unlocked` | Compare with the bolt and both displays. Record any mismatch. `Opened` is a distinct wire value; verify actual retraction if it appears on unlock. |

Allow for delayed motor start (5–15 s observed). The firmware watches a command for up to 60 s; the CLI deadline is 150 s. `./scripts/status-eq3.sh -w` watches the board snapshot. Shortening `pollIntervalSec` increases read frequency; it does not make the motor faster.

## Record a failure

Record the firmware build, request source and target, starting and ending **physical** position, HomeKit current/target, MQTT state, and `/eqiva/status` before and after (`lastJob.stage`, `error`, `lockStatus`, `statusRaw` when present, `commandSent`, `motionSeen`, `verifiedAgeMs`). Script snapshots and verdicts are in `/tmp/eqiva/eq3_status.jsonl` and `/tmp/eqiva/eq3_cli.log`.

Use the [reliability plan](PLAN.md) for stale-cache, overlapping-request and power-loss tests. [BENCH.md](BENCH.md) holds observations; [PROTOCOL_NOTES.md](PROTOCOL_NOTES.md) explains the wire values.
