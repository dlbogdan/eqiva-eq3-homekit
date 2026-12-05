# Milestone 1 bench plan and results

Bench observations through check 40. Use [FIELD.md](FIELD.md) for the procedure
and [PLAN.md](PLAN.md) for the open lock-reliability tests.

## Setup to record once

| Item | Value |
| --- | --- |
| Board actually used | Unexpected Maker **TinyS3** (`ESP32-S3FN8`: 8 MB flash, 8 MB quad PSRAM, native USB), `/dev/cu.usbmodem2101`, config `sdkconfig.defaults.tinys3` + `with_ota_8mb.csv`, build dir `build-tinys3`, setup AP `HK_FA4F9B6A`. Every session row and every memory figure below came off this board. Correction 2026-12-05: this row used to name the ProS3, which is on the bench but has never produced a lock measurement |
| Board 2 (spare, unused for measurements) | Unexpected Maker ProS3 (ESP32-S3, 16 MB quad flash, 8 MB **quad** PSRAM) |
| Lock 1 serial / firmware | not recorded |
| Lock 2 serial / firmware | not recorded |
| Lock firmware versions (`application_version` per lock) | **still not recorded, after 37 checks.** `PROTOCOL_NOTES.md` makes every message-shape assumption rest on this; it costs one `CONNECTION_INFO` log |
| Wi-Fi RSSI at bench position | −55/−57 dBm (check R3) and −40 to −42 dBm (check 10), read from the board's own session lines |
| Power source and current measurement | USB - laptop or power bank, per `FIELD.md`; no current measurement has ever been taken |

## How a run is executed

The bench scripts in `scripts/` are the intended way to drive milestone 1: they
find the board without typing its address, print one line per snapshot, and
append every snapshot to `/tmp/eqiva/eq3_status.jsonl`, which is what the timing
and memory tables below are built from.

```sh
./scripts/status-eq3.sh              # one snapshot: registration, last job, heap
./scripts/status-eq3.sh -w           # keep watching until Ctrl-C
./scripts/pair-eq3.sh                # Key Card comes from the clipboard (pbpaste)
./scripts/act-eq3.sh s               # status read over BLE, no motion
./scripts/act-eq3.sh u               # unlock; use l instead to lock
./scripts/flash-eq3.sh               # build, verify the image offline, flash app + web
./scripts/ota-eq3.sh --dry           # build + verify, push nothing: the rehearsal
./scripts/ota-eq3.sh                 # push web + app over the network, reboot, confirm
```

`ota-eq3.sh` is the network equivalent of the cable path, for when the board lives by
the door. It builds, runs the same cold verification as `flash-eq3.sh --verify`,
refuses an image bigger than its partition, pushes the littlefs image then the app
(both with `?skipReboot=true`), reboots, then confirms against the board itself: the
firmware version and OTA slot over the WebSocket (`scripts/eq3_ws.mjs` - no GET
carries the version), and the asset names the board serves compared with what the
build produced. Two facts it exists to handle, both measured on the live board
2026-12-04:

- The version the board can report is the **nearest git tag truncated to 31
  characters**, not the commit: `eqiva-onboarding-iphone-2026-12-03-6-g8c6bfca`
  arrives as `eqiva-onboarding-iphone-2026-12`. Commits do not move it, tags do, and
  two tags sharing a 31-character prefix are indistinguishable over the air. So the
  script refuses to push an image whose version equals what the board already
  reports: after such a push the only evidence anything changed is the slot flipping,
  and a second push flips it back. Tag what you push.
- TinyS3's web image is padded to 1,835,008 bytes. Its byte length measures
  transfer size, not filesystem use. An interrupted web push can leave the UI
  unavailable because the partition is erased before the upload completes.

`flash-eq3.sh` exists because the short form of the command loses the web assets:
it builds with `idf.py build` rather than `app` (only `build` regenerates the
littlefs image), flashes the app **and** the filesystem partition with offsets
read from the build's own `flash_args`, and verifies the image cold first - newer
than `data/src`, its asset names equal to `data/dist/assets`, and its own
`index.html.gz` referencing only files the image holds. `--verify` runs those
checks without opening a port. Nothing in it talks to the board over the network:
what the board is running is `status-eq3.sh`'s business, on purpose.

The board address is resolved from `EQ3_HOST`, then `~/.eq3host`, then the
`sta ip:` line in the board's own boot log, then one scan of the local /24. A
`curl` of the raw API still works; the bodies must be JSON, because the
endpoints parse the body with cJSON - a form-encoded `--data-urlencode` is
answered with 400 "Failed to parse JSON body", which looks like a card problem
and is only a content problem.

```sh
idf.py -p /dev/cu.usbmodem* flash monitor

B=http://<board-ip>            # plain HTTP on port 80; no TLS, no auth
curl -s $B/eqiva/status | python3 -m json.tool

# register a Key Card (pairing mode first: hold the lock's open button 5 s)
curl -s -X POST -H 'Content-Type: application/json' \
  -d '{"card":"M...K...NEQ...","name":"ESP_HOMEKIT"}' $B/eqiva/pair

# actuation and reads
curl -s -X POST -H 'Content-Type: application/json' -d '{"action":"lock"}'   $B/eqiva/action
curl -s -X POST -H 'Content-Type: application/json' -d '{"action":"unlock"}' $B/eqiva/action
curl -s -X POST -H 'Content-Type: application/json' -d '{"action":"status"}' $B/eqiva/action

# poll interval (0 = command only) and the held-link diagnostic mode
curl -s -X POST -H 'Content-Type: application/json' -d '{"pollIntervalSec":300}' $B/eqiva/settings
curl -s -X POST -H 'Content-Type: application/json' -d '{"persistentLink":true}' $B/eqiva/settings

# After an interrupted registration, preserve the credential and try a fresh read.
./scripts/act-eq3.sh s
```

The boot log is the primary record: opening the serial port resets the chip and
it prints the app's log from the start (see `BUILD_RECORD.md`). A capture script
is enough; no monitor or buttons. `scripts/eqiva_console.py` needs pyserial,
which is only in the ESP-IDF environment:

```sh
~/.espressif/python_env/idf5.5_py3.14_env/bin/python scripts/eqiva_console.py 240 --reset \
  > /tmp/eqiva/tinys3_boot.log 2>&1 &
```

The bench board used to be configured as PN532 with no reader attached, which
filled every boot with `Error establishing PN532 connection` every few seconds.
That configuration is history: the reader type is now `none` (3), the reader task
does not start, and the spam is gone (BENCH check 13, measured 2026-12-02). Keep
the filter for a board that is still set to PN532, and trust an unfiltered console
on this one:

```sh
grep -avE 'Pn532Reader|NfcManager' /tmp/eqiva/tinys3_boot.log   # only if reader type != none
```

Every session already logs one line with all stage timings, the RSSI pair and
the outcome (`EqivaBle`), so the serial log is the primary record and
`/eqiva/status` is the cross-check between runs.

## Log file convention

One file per board and role, overwritten by the next run, all in `/tmp/eqiva`:

    /tmp/eqiva/tinys3_build.log   /tmp/eqiva/tinys3_flash.log   /tmp/eqiva/tinys3_boot.log
    /tmp/eqiva/esp32_build.log    /tmp/eqiva/esp32_flash.log    /tmp/eqiva/esp32_boot.log
    /tmp/eqiva/pros3_build.log    /tmp/eqiva/pros3_flash.log    /tmp/eqiva/pros3_boot.log

Board names: `tinys3` (TinyS3, `/dev/cu.usbmodem2101`), `esp32` (classic WROOM-32,
`/dev/cu.wchusbserial210310`), `pros3` (ProS3). No timestamped or per-experiment
variants: a run replaces the previous one, and whatever matters from a log is
written into `BUILD_RECORD.md` before the next run overwrites it. Durable
binaries, such as the original firmware image of the classic board, are never in
`/tmp`: they live in `~/Dev/eqiva-bench/` with a `SHA256SUMS`.

Before starting a long run, share the files to follow, for example:

```sh
tail -F /tmp/eqiva/tinys3_build.log /tmp/eqiva/tinys3_flash.log /tmp/eqiva/tinys3_boot.log
```

On the TinyS3, `--before usb_reset --after watchdog_reset` successfully flashed
the app without touching the board. When it is already in the ROM loader, use
`--before no_reset`. `--after hard_reset` left the TinyS3 in the ROM loader
during the recovery run; `waiting for download` confirms that state.

## Checks that need no lock

Run before the acceptance table, because each one is a way to lose an afternoon
without a lock in range. All on the TinyS3, 2026-12-02.

| # | Check | Pass criterion | Result |
| --- | --- | --- | --- |
| R1 | NimBLE host syncs with the controller | boot log: `NimBLE host synced with the controller` | pass, 1415 ms after boot |
| R2 | A session against an unreachable address fails honestly | `stage=scan error=peer-not-found`, total ≈ 5000 ms, no crash, Wi-Fi still up | pass, 5002 ms |
| R3 | `/eqiva/status` answers during a BLE job | HTTP 200 while a 5 s scan runs, `wifiRssi` reported | pass, −55/−57 dBm |
| R4 | Failed registration stores nothing | `Staged pairing…` then `Dropped unconfirmed pairing record`, and after a reboot the boot log lists no lock | pass |
| R5 | Interrupted registration can be cleared | `POST /eqiva/forget {"confirm":true}` → `{"success":true,"registered":false}`, empty after reboot | pass (needed a store fix, see `BUILD_RECORD.md`) |
| R6 | Pairing in flight is visible | `/eqiva/status` shows `registered:true pendingPairing:true` while the session runs | pass |
| R7 | Snapshot survives a reboot | after reset, `registered`/`pendingPairing` match NVS and polling is armed | pass (same fix as R5) |

## First sessions against a real lock — 2026-12-02

Every session the board ran once a credential existed, from the bench archive
(`/tmp/eqiva/eq3_status.jsonl`). Milliseconds. All with Wi-Fi associated, lock at
−57 to −80 dBm. The CCCD mode changed during this set, which is what the
subscribe column tracks: 201 ms when the descriptor was left alone (plus a probe
read, since removed), 452–552 ms when it was written. No column is averaged
across the two.

| time | trigger | stage/error | lock reported | scan | connect | discover | subscribe | init | action | close | total | notify |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 10:38 | pair | close/ok | - | 1255 | 1212 | 949 | 201 | 199 | 6602 | 0 | **10820** | 5 |
| 10:47 | status | close/ok | unknown | 2870 | 1119 | 699 | 201 | 199 | 2 | 549 | **5841** | 3 |
| 10:47 | status | scan/peer-not-found | - | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **5004** | 0 |
| 10:48 | reconcile | close/ok | unknown | 3772 | 2153 | 649 | 201 | 199 | 2 | 398 | **7576** | 3 |
| 10:48 | reconcile | close/ok | unlocked | 2459 | 1135 | 749 | 201 | 199 | 1452 | 748 | **7146** | 5 |
| 10:48 | reconcile | close/ok | unlocked | 2048 | 1163 | 799 | 201 | 199 | 2 | 698 | **5312** | 3 |
| 10:49 | reconcile | command/timeout | moving | 4461 | 6134 | 799 | 201 | 199 | 2 | 498 | **18496** | 3 |
| 10:50 | reconcile | close/ok | locked | 3461 | 1131 | 599 | 552 | 149 | 2 | 749 | **6843** | 3 |
| 10:50 | reconcile | close/ok | locked | 153 | 5124 | 799 | 452 | 148 | 2 | 749 | **7629** | 3 |
| 10:50 | reconcile | command/timeout | moving | 7 | 1288 | 849 | 452 | 348 | 2 | 698 | **9846** | 3 |

What the numbers say:

- A complete session costs 5.3–7.6 s, and scan and connect dominate it: scan
  7–4461 ms, connect 1.1–6.1 s. Discover is a steady 0.6–0.9 s, sessionInit
  0.15–0.35 s, close 0.4–0.75 s.
- `subscribe` was 201 ms when the CCCD was left alone and 452–552 ms when it was
  written, and it is 0 ms on the current build, which neither touches the CCCD
  nor probes the characteristic value.
- Both failures are the same defect, not two: `stage=command error=timeout` with
  the lock reporting `moving`, and stage timings summing to about 3.6 s against a
  total of 9.8 s and 18.5 s. The unaccounted ~6 s in each is exactly one
  `messageMs` slice - the code waited once, heard nothing, and called the
  actuation failed while the bolt was travelling.
- The lock does not volunteer a status while the motor runs, and the operator
  measured 5–15 s between the command and the bolt starting. Fix: keep polling
  (a fresh `STATUS_REQUEST` per quiet window) until a terminal position or the
  action budget, with the budget now 60 s for an actuation and 12 s for a read
  that only asks.
- `scan/peer-not-found` immediately after a successful session (10:47) is the
  lock not advertising for a while after being connected, not a lost credential.
  Space manual commands at least ~10 s apart.
- `notify` is 3 for a read and 5 when the lock answers more (pairing, or a
  motion report). `lock=unknown` at 10:47 and 10:48 is a value the lock itself
  reported, just after registration; it is published as unknown, never as jammed.

## Acceptance checks

| # | Check | Pass criterion | Result |
| --- | --- | --- | --- |
| 1 | Key Card registration | pairing accepted, `/eqiva/status` reports `credentialConfirmed`, lock shows a new user | pass — `close/ok`, `credentialConfirmed:true`, user id 4 assigned, new user visible in the vendor app, lock beeped at the door |
| 2 | Credential survives reboot | after reset, a status read authenticates without re-pairing | pass — authenticated reads after unplugging and after an app-only re-flash; `registered`/`userId` come back from NVS |
| 3 | Status read | lock status matches the physical bolt position | pass — `locked` and `unlocked` matched what was seen; the lock also reports `unknown`, which is published as unknown |
| 4 | Lock/unlock over a fresh session | Requested position physically observed and confirmed by a terminal read | Partial after the Dec 3 fix. Earlier code accepted the pre-motion position as final. Check 35 measured **MQTT lock**: `cmd=true motion=true`, state 5 → 1 in 12 s. Check 37 was a manual key turn. Neither demonstrates remote unlock. Record both directions per interface per [PLAN.md](PLAN.md). |
| 5 | Physical button change | seen at the next poll, no phantom command issued | not run |
| 6 | Reconcile rule | request for the state already held costs a read, no motor sound | partial — every boot reconcile read and issued no command (`action` 2-3 ms, no motion heard); the deliberate "request the state it already holds" case is not run. **Stricter since 2026-12-03, and that is the point:** the skip is now decided by the position's own word only (`motion::alreadyAtTarget`), so an `Opened` answer no longer counts as an unlocked bolt and will not suppress an unlock — that substitution was the second reason unlock never reached the lock. `commandSent:false` in the status answer is now the positive evidence that nothing was asked, and `act-eq3.sh` prints it. **Entry point since 2026-12-05:** `request-eq3.sh decide` asks the board for the position its own last read named and fails unless `counters.commandsSent` stays flat while `counters.writesSkipped` moves by one - so the deliberate case can now be run without standing at the door. Still not run |
| 7 | Link failure honesty | lock out of range gives a stage/error pair, state stays at last verified value, never jammed | pass — `scan/peer-not-found` and `command/timeout` never produced a jammed state; the published state stayed at the last verified value through both |
| 8 | Rejected credential | wrong key gives `AuthenticationFailed`, state reported unknown | not run |
| 9 | Power loss mid-pairing | pending credential recovers or is discarded, no silent slot burn | not run — the failed-pairing discard is covered by R5, a reset during a live pairing is not |
| 10 | Wi-Fi stays up | HomeKit reachable during every BLE job | pass — `/eqiva/status` answered during and between every job above, Wi-Fi −40 to −42 dBm while BLE ran |
| 11 | No unsolicited actuation | a reboot with the bolt unlocked produces a read and **no** command; `/eqiva/status` reports `autoActuation:false` and the log names the refusal and who asked | pass — measured on the fixed build: boot logged `Auto-actuation is OFF`, then a status read and no command. Before the fix the same boot ran the motor for 7.6 s and reported `locked`. Re-measured after the source fix (2026-12-02, `/tmp/eqiva/tinys3_boot_nfcnone.log`): `[4499][W][EqivaCtrl] the lock layer itself asked for locked; auto-actuation is off, so this is a read, not a command` |
| 12 | Pairing from a phone on the access point | a phone joined to the board's AP opens the portal, scans a Key Card with the camera, and the registration succeeds without the board ever joining the home network; record `scan/connect/total` against the station-mode table | partial, owner-run 2026-12-02 — on the access point the phone reached the board and **the Key Card scan worked in Safari**; the same button inside iOS's Captive Network Assistant window closed that window and the phone rejoined the home AP, so the photo never arrived. Two defects found on the way, both fixed: `/eqiva` was not reachable on the AP at all (every unlisted `GET` answered `302 -> /captive-portal`, typed or linked) and pairing was being offered inside the assistant, which cannot open a camera sheet. Not established: a registration **completed** from the AP, and the `scan/connect/total` row for AP mode. One side effect of the run: the board's credential was erased on purpose, so the user-4 credential behind checks 2-9 is gone and needs re-pairing |
| 13 | NFC reader type `none` | boot logs `NFC disabled: no reader, no reader pins, no polling task`, the PN532 reconnect error stops appearing every 5 s, `/system` reports `nfcReaderType:3`, and the Home app still locks and unlocks | pass on the firmware side, owner-set 2026-12-02 — boot logged `NFC reader type: none (3)` then `NFC disabled: no reader, no reader pins, no polling task. HomeKit control only.`, and the `Error establishing PN532 connection` spam that filled every boot all day is gone. Not checked: the Home app side, since the board is not paired into Home yet |
| 14 | A person asked, with auto-actuation off | a Home app unlock moves the bolt while `autoActuation:false`, and the log says `HomeKit asked for unlocked` rather than refusing; and if the bolt does **not** get there, the Home app stops showing `unlocking` on its own | not run on HomeKit — the plumbing is proven by reading (`LockTargetState::update()` publishes source `HOMEKIT`, `setTargetState` now forwards it into `HW_ACTION`), and the refusal side is proven by check 11. Needs the board paired into the Home app |
| 15 | Reset Lock button | Misc -> Quick Actions -> Reset Lock names the lock address and user id in the confirmation, and after confirming it `/eqiva/status` reports `registered:false` and a later read fails `not-registered` | partial, owner-run 2026-12-02 — the button exists, rendered, and was pressed: the board's credential is gone. So the earlier "never seen rendering" caveat is closed. Not captured: the confirmation text, or a `/eqiva/status` reading after the forget, so the naming and the post-state are still taken on trust. Check 12 records what it cost: the credential behind 2-9 is gone |
| 16 | A board with nobody paired lands on the pairing page | opening the bare board address goes to `/eqiva` and shows the pairing card, so the first thing an owner sees is the thing worth doing | not run — the redirect lives in `routes/hooks.ts` and fires only on a definite `registered:false` from `/eqiva/status`, bounded by 1.5 s; a board that does not answer keeps the dashboard, and `/captive-portal` is unaffected |
| 17 | Joining a network hands the phone over, and the setup AP goes away | after a successful join the portal shows the new address and one link; that link is served by the **access point** (`/join`), because while the phone is still on it the home-network address is unreachable; the visit closes the access point, the handoff page counts down and then moves to `http://<new-ip>/eqiva`, and the board never reboots | pass, 2026-12-02, owner-run end to end on an iPhone, and the board's own log for that run: `MISCDATA successfully saved and updated` → `Station is up: closing the setup access point in 300 s` → 15 s later `Setup access point closing now: the person asked to be handed to the board's address` → `Setup access point is off; the board is reachable at 10.9.30.144` → 2 s later `Setting up routes...` (the full route table is re-picked, so the LAN address serves the normal UI without a reboot). Owner: "that was flawless... i didn't even had to copy paste the link, when I pressed the captive portal button to open in Safari it brought the 'open in safari' pop-up straight away" — so the Safari hand-off that the earlier runs could not get is reached once the board answers Apple's connectivity probe as connected. **Two defects the owner found by using it**, both fixed the same day: (a) the link was relative, and inside iOS's captive window the document host is Apple's, so "copy link" gave `http://captive.apple.com/join` — a link to Apple. Now the board names the address (`ap_url` in the save answer, `?ap=` through the portal's one reload) and the panel also prints it as selectable text. (b) the handoff page spent its only automatic attempt with `location.replace`, so an early jump left Safari's "can't connect" with no back and nothing to press; it now shows a visible countdown 6→0 and puts the **Open the board now** button on screen *before* attempting the jump. Still not measured: how long the phone actually needs to roam off the access point, so the 6 s is still an estimate — the retry idea was declined in favour of the manual button. **Superseded 2026-12-03**: the handoff page, `/join`, the countdown and the close-on-tap are all removed (BENCH 20). What still stands from this row is the mechanism — the board answers Apple's connectivity probe with Apple's exact `Success` body after a successful save, and that is what makes iOS offer *Open in Safari* — and the absolute-link requirement |
| 18 | The setup access point is still receivable after a **Reset Wi-Fi** | a phone lists `HK_…` and associates with it on a board whose stored Wi-Fi credentials were erased | pass, 2026-12-02, after the fix; owner: "I joined it and it works", and the board agrees: `station: d4:ce:40:e3:0c:e2 join, AID=1, bg, 20` then `DHCP server assigned IP to a client, IP is: 192.168.4.2`, `clients=1`. Before the fix it was invisible to two iPhones and to a Mac while the driver reported `ssid='HK_FA4F9B6A' hidden=0 channel=11+0 proto=0x03 auth=3(wpa2_psk) pmf_required=0`, stable over 60 s. Cause: the TinyS3 15 dBm transmit cap sits in `HomeKitLock.cpp` inside `homeSpan.setWifiBegin`, which runs only when HomeSpan begins the **station** with stored credentials - erasing them left the chip at full power, and this board family stops producing a hearable access point at full TX power with native USB (vendor note: `help.unexpectedmaker.com/docs/boards/wifi-stability-issues`, affected cases include "operating an access point"). Fix: `apply_wifi_tx_power_limit()` on the access-point path as well, plus `pick_setup_ap_channel()` choosing the quieter of 11 and 6 by scan rather than pinning to 11. After: `Wi-Fi transmit power limit applied: 60 quarter-dBm`, `AP state: channel=6+0 tx=60`, then the join above. Channel congestion is a separate, real factor here (four Skynet BSSes at -53 dBm on channel 11) but was not sufficient to explain the failure: a quiet channel alone did not help. |
| 19 | Raising the setup access point while the board is already on the home network | access point and station coexist, and each address serves its own route table | **not as expected**, 2026-12-02, measured twice over the console after `Misc -> Start AP` (request from the LAN): `Wi-Fi disconnected: 8 (ASSOC_LEAVE)` at the moment the access point is raised, then `mode : sta + softAP`, and from then on the board's LAN address answers **nothing** — repeated `curl` attempts over about two minutes all timed out. Only the portal's own save path brings the station back. Consequence for the bench: while the setup access point is up the board is reachable only at `192.168.4.1`, so laptop-side checks over the LAN are blind during exactly the onboarding window, and the serial console is the only complete view. Consequence for the phone: any link, QR or typed address pointing at the home-network address in that window is dead — which is why the portal's link is the access point's own address, `http://192.168.4.1/eqiva` |
| 20 | Onboarding on the access point, ended by the registration | after a portal save the access point **stays up** with nothing scheduled to close it; the portal's single button is the access point's own `/eqiva`; a registration completed over that access point closes it and restarts the board, and the page shows a landing card with `http://<board-ip>/` as a link before that happens; a board that is already registered is **not** closed or restarted by anyone opening the page over the access point | not run — written 2026-12-03 with `d8b2e49`, which deletes the four timers that used to govern this (12 s, 45 s, 300 s, an activity extension). All four closed an open setup network under a person who was still working; the 45 s association grace, armed by the Wi-Fi callback and first-caller-wins against the save's 300 s, is what killed the pairing page twice that day. Cold-verified in the artifacts instead: the hold and handoff log strings are gone from the app image, the registration strings are present, `/join/starting` is gone from the bundle. Needs a phone and a free user slot in the lock |
| 21 | A **Wi-Fi reset** on an already-onboarded board ends at the save | after **Reset Wi-Fi** the board reboots with no stored SSID, so HomeSpan raises the setup access point at boot; joining it, saving working credentials, and finding the lock already registered should end the visit without a lock page and without consuming a slot | **run 2026-12-03, owner, failed as designed**: the save worked and the access point was torn down about two seconds later, before the ending card's button could be pressed. So the ending fires, but a card that waits for a click cannot survive it. That is what the ending page in check 22 replaces. Also confirmed by this run: HomeSpan's boot-time auto-start of the access point, and that nothing else closes it. No user slot consumed |
| 22 | The ending page `/go` closes the visit without a button | the portal (already-registered board) and the pairing page (registration just completed) both move themselves to `http://192.168.4.1/go`; that page is plain inline HTML the board serves itself - no assets, no fetch - it names the board's home address as a button and as copyable text, counts 12, and opens it; the access point closes and the board restarts while the count runs | host-verified, on the bench **not yet run**: the substitution was compiled out of the shipped source and the rendered page asserts two URLs substituted, no placeholder left, the anchor present, and its script run against a stub DOM giving 12 counted ticks, the address on screen the whole time, and exactly one `location.replace` to `http://<board-ip>/`. The unmeasured part is the phone: whether 12 s covers iOS rejoining the home network after a board restart, measured earlier at 7-10 s without a restart |
| 23 | The setup access point ends only on the browser's explicit request | `GET /eqiva/status` changes nothing: after a registration completes over the access point it keeps answering, keeps `registered:true`, and logs no teardown. The restart comes from `POST /setup/finish`, sent by the continue page once it is loaded in the browser, whether or not a lock is on the board; the page then waits for `GET /setup/ready` on that address before navigating. A board with no lease answers 409, keeps the access point up and does not restart | host-verified, on the bench **not yet run**, written 2026-12-03. Host: the shipped `SetupContinue` script run against a stub DOM and a fake fetch - finish is posted exactly once and on the page's own (access point) origin, the readiness polls are `GET`s on the board address, navigation happens once on the first 204, a 409 refusal is shown and never navigates, and after 30 s of unanswered polling it stops with the address still on screen; the portal continue page sends no second finish request. Cold in the artifacts: the app image no longer contains the status-driven reason `a lock was registered over the setup access point` and does contain `the browser continued after Wi-Fi setup`. Needs a phone: what to watch is whether iOS still has the page open when the access point dies, which stays unmeasured |
| 24 | One landing page, and it ends the access point in every case | after a save the portal offers **Continue to main setup** pointing at `http://192.168.4.1/captive-portal?continue=1` (the access point's address: a home-network literal is unreachable while the phone is still associated with the board's AP, because nothing forwards between the two interfaces); that page, loaded on the board's own address, posts the finish (access point off, board restarts) and waits for `GET /setup/ready` before opening the dashboard. Registration is no longer part of the access point's life: a fresh board is sent to the lock page by the dashboard's own redirect, over the home network. `http://192.168.4.1/eqiva` remains for the door-only case, where there is no address to hand over and the access point therefore stays up | host-verified, on the bench **partially run**, written 2026-12-03. Host: the shipped portal mount run against a stub window posts `/setup/finish` exactly once and relatively (so it reaches the board over the access point while that is the only path to it), derives the continue link as an absolute LAN address, refuses to offer one when the lease is `0.0.0.0`, and reloads itself on its own origin carrying the address; `SetupContinue` polls with GETs, navigates once on the first 204 and gives up after 30 polls with the address still on screen. Console capture of the previous build (`/tmp/eqiva/serial_door_run.log`, 600 s): the phone joined the access point at t+43 s (`station: d4:ce:40:e3:0c:e2 join`, `DHCP server assigned IP to a client, IP is: 192.168.4.2`), the station failed with `201 (NO_AP_FOUND)` four times and then associated at t+103 s (`connected with Skynet-Machines ... channel 11`) taking `sta ip: 10.9.30.144` **while the access point stayed up with the phone still on it** (DNS traffic from `192.168.4.2` runs to the end of the capture, `clients=1`), and nothing closed the access point. Unproven by that capture: it ran the previous gate, and the run was cut short before any link was followed, so the hand-off itself is still unmeasured |
| 25 | The one decision that closes the setup access point is a function with a host test | `main/include/SetupFinish.hpp::decide` is now the whole gate, and `testSetupFinishGate` pins its cases: the access point's address and the home-network address are each accepted (the second is the phone that has already roamed, which the previous gate refused), a `Host:` with a port is accepted, a `Host:` naming anything else is refused, no `Host:` is refused, a prefix of an address is not taken for the address, a board with no lease is refused with the only message the flow should ever show, and a board that was never given settings this session is refused separately. The gate has misfired twice in two days, both times in front of a person; it should answer to a check, not to a door test | host-verified, run 2026-12-03 (host suite 193 checks / 0 failures, 16 of them this gate), firmware compiled against the same header and cold-checked in the app image: the three refusal reasons and the three messages are in `build-tinys3/HomeKey-ESP32.bin`, the old `handoffSeen=%d stationHasAddress=%d` log and the old `Wi-Fi setup is not ready to finish` string are not |
| 26 | The board ends the access point on the phone's request, measured end to end up to the hand-off | second door run of the new flow, console attached (`/tmp/eqiva/serial_run3.log`), board freshly flashed with the access-point continue link: phone joined `HK_FA4F9B6A` at t+16.4 s and took `192.168.4.2`; iOS probed `/hotspot-detect.html` at t+17.5 s and was answered **captive** (so the portal window was correct); the save brought the station up at t+36.2 s with `sta ip: 10.9.30.144` at t+37.4 s while the access point stayed up with the phone on it; iOS probed again at t+38.3 s and was answered **connected**, which is the line that says the phone left the portal window for Safari; `Finish requested: host='192.168.4.1' lan=10.9.30.144 ap=192.168.4.1 mode=3 apClients=1 handoff=1 station=1` at t+46.1 s, so the continue page reached the board over the access point and the gate accepted; `Ending the setup access point: the browser reached the Wi-Fi setup landing page`, the phone left with reason 2 (deauthed by the board), `Setup access point is off (mode 3 -> 1)` at t+48.1 s, software restart, and the board came back as a plain station at `10.9.30.144`. Everything the board is responsible for worked, on the second try, without a laptop | measured 2026-12-03. **Not measured: the last hop.** The page never polled or navigated, because it took the hand-over address from its own URL and the continue link carries none - so it told the person "your network did not give the board an address" at the very moment the board held `10.9.30.144` and closed its access point, then offered `/eqiva` on an address it had just killed. Whether the iPhone roamed, and whether a page holding the real address navigates on the first 204, is still unproven on a phone |
| 27 | A page that navigates itself never leaves iOS's captive window, so the hand-off is a tap and the hand-over runs inside the app | a countdown on the landing page (added at the owner's request) navigated to the continue page and produced exactly what it was meant to avoid: both screens still read `Not Secure - captive.apple.com` / **Captive Wi-Fi** on `HK_FA4F9B6A` (screenshots, 2026-12-03), so the scripted navigation stayed inside the Captive Network Assistant window, and that window closed when the access point closed under it. Consistent with the 2026-12-02 measurement that an automatic hand-off (x-safari scheme, iframe) does not prompt. Removed with it: the countdown and the separate continue page. The landing link is now `http://192.168.4.1/?continue=1` - the app itself - and `routes/hooks.ts` starts the hand-over on that query, so the sequence (finish, address from the reply, poll, navigate) runs in the page the person already wants (`lib/services/setupHandoff.ts`, rendered by `routes/index.svelte`); the navigation is hidden mid-hand-over because the pages it links to are not served over the access point | measured 2026-12-03 (the two screens) and host-verified (the hand-over service run against a stub fetch: one relative POST, polls are GETs on the address the board named, one navigation on the first 204, give-up after exactly 30 polls keeping the address, a 409 shows the board's own reason and polls nothing, an accepted finish naming no address is an error; the landing page keeps exactly one timer and one scripted navigation - the deferred reload - and offers `/?continue=1`; `?continue=1` starts the hand-over instead of loading the dashboard). Still unmeasured on a phone: the tap handing off, the phone roaming, and the app following the board to its home-network address |
| 28 | Over the setup access point the app is served on `/eqiva`, not `/`, and a hand-over link on `/` silently re-enters the portal | the hand-over link was `http://192.168.4.1/?continue=1`; the board logged `'/?continue=1' answered as captive (302 to the portal)` (console, 2026-12-03, t+36 s, 12 s after the same network had been probed as *connected*), so the person came back to the portal at `192.168.4.1`, the app never loaded, nothing sent `POST /setup/finish`, and the access point stayed up. Reason is in the captive route table by design: `{"/*", HTTP_GET, handleCaptivePortal}` 302s everything to `/captive-portal` (which is what gives iOS its portal page) and only `/captive-portal` and `/eqiva` are registered as SPA shells. The link is now `http://192.168.4.1/eqiva?continue=1`, `hooks.ts` honours `?continue=1` on any path and loads no page data, and `layout.svelte` renders the hand-over in place of whichever page was asked for (so it works on the path the access point actually serves) | measured 2026-12-03 (the 302 in the board's log; and note what that run also confirms again: phone joined at t+14 s and took 192.168.4.2, the save brought `sta ip: 10.9.30.144` at t+29 s, probe answered **connected** at t+30 s) and host-verified (the shipped link derives to `/eqiva?continue=1`; `?continue=1` starts the hand-over on `/` and on `/eqiva` and loads no page data; a plain `/eqiva` or `/` load is untouched; the layout renders the hand-over and `routes/index.svelte` does not). The hand-over itself has still never been walked on a phone: no run has yet reached `Finish requested` after this change |
| 29 | The whole phone onboarding, in one boot, measured | second walk of the finished flow, iPhone plus console (`/tmp/eqiva/serial_run7.log`): the boot raised the setup access point on its own at t+10.1 s because the board held no saved Wi-Fi credentials (check 30), the phone joined `HK_FA4F9B6A` at t+70.8 s and took `192.168.4.2`; the save re-connected the station (`WiFiTest Connected to Skynet-Machines, RSSI: -49`) with `sta ip: 10.9.30.144` at t+85.7 s, while the access point stayed up with the phone on it; iOS probed at t+86.2 s and was answered **connected**; the tap on **Continue to main setup** arrived as `Finish requested: host='192.168.4.1' lan=10.9.30.144 ap=192.168.4.1 mode=3 apClients=1 handoff=1 station=1` at t+92.8 s and was accepted; `Ending the setup access point: the browser reached the Wi-Fi setup landing page`, `Setup access point is off (mode 3 -> 1)` at t+94.8 s with the phone deauthed (reason 2); the board restarted and came back as a plain station, `connected with Skynet-Machines` at t+7.0 s and `10.9.30.144`, **access point never raised again**. The person's account of the same run: the tap opened the app in Safari, the app ended the access point, and it followed the board to the leased address - no laptop, no second network to join by hand, nothing left up afterwards | measured 2026-12-03, twice (the first walk at `/tmp/eqiva/serial_run6.log` t+276 s onward, ending the same way). Note what this run also shows: the boot's access point came from the board having no credentials, so the save at t+85.7 s is what brought the station up; a *failed* save on such a boot leaves no lease and the finish is then correctly refused |
| 30 | A boot whose only network is the `HK_…` access point means the board holds no saved Wi-Fi credentials; nothing else raises that access point | HomeSpan says it out loud once its log level is raised by typing inside the 1-second boot window: `*** WIFI CREDENTIALS DATA NOT FOUND.  AUTO-START OF ACCESS POINT ENABLED...`, and that path is `processSerialCommand("A")` -> `apFunction()` -> `HomeKitLock::apStarted()` -> `conn_cb(0)` -> `start_setup_ap()` (bench probe, 2026-12-03, `/tmp/eqiva/boot_probe.py`). It is the **only** caller of `conn_cb(0)` in the tree, so no station-down report can raise the setup access point: the "polling race strands the station" reading I held earlier is wrong, and no code was changed on account of it. Supporting facts from the tree: `Span::poll()` starts and retries the station only `if(strlen(network.wifiData.ssid)`, so with no credentials there is nothing to retry; the captive-portal save writes that same blob (`homeSpan.setWifiCredentials`, `main/WebServerManager.cpp:1828`), which is why a finished run's reboot boots as a plain station; HomeSpan's `A` path calls `WiFi.disconnect()` with `eraseap=false`, so **Start AP does not forget the network**; `/reset_wifi_cred` clears it, by design | measured 2026-12-03 on the bench board: three cold boots with `mode : sta + softAP` at t+4.5 s, `Setup access point HK_FA4F9B6A` at t+10.1 s and no `connected with` line anywhere, then the credential-free confirmation above |
| 31 | The onboarding page logic is checked on the host, without a phone or a browser, and the checker is in the repo | `scripts/check-web-eq3.sh` runs `test/web/handoff_flow_test.mjs`, which loads the shipped files (`lib/services/setupHandoff.ts`, `routes/captive-portal/index.svelte`, `routes/hooks.ts`, `routes/layout.svelte`, `lib/components/SetupHandoff.svelte`) and runs them: the hand-over service against a stub `fetch` (one relative `POST /setup/finish`, polls are GETs on the address the board named, exactly one navigation on the first 204, give-up after exactly 30 polls with the address kept, a 409 shows the board's own reason and polls nothing, an accepted finish naming no address is an error), and the pages for the properties the real failures violated (the link derives to `http://192.168.4.1/eqiva?continue=1`; the landing page holds exactly one timer and one scripted navigation, the deferred reload that makes iOS re-probe; `?continue=1` starts the hand-over on `/` and `/eqiva` and loads no page data; the layout renders the hand-over, the dashboard route does not; the waiting line is the 5 words the owner chose, not the prose that was removed) | 38 checks, 0 failures, run 2026-12-03 from the repo root **and** from an unrelated directory to prove the suites resolve their inputs from their own location. Negative control, twice, on purpose: putting the link back to `/` fails the suite, and making `?continue=1` not start the hand-over fails the suite with exit code 1 - so the checks are not vacuous. It sits next to the C++ host suite for the same reason: nothing else here verifies front-end behaviour, and this half of the product is the half that failed at the door (checks 27, 28) |
| 32 | The bolt decision is a function with a host check, and HomeKit is never told something HAP forbids | `components/eqiva/include/eqiva/motion.hpp` holds the whole actuation decision - is this report a position, does this read justify skipping the command, what does this post-`COMMAND` report mean - and `testBoltMotionPolicy` pins it to the measurements: the first report after a command naming the pre-command position must **not** end the session, `Opened` must never justify skipping an unlock but must count as evidence once a command was sent, `Moving` and `Unknown` are never a verdict, and "never moved" is distinguished from "moved and ended elsewhere". On the HomeKit side: nothing may write `UNLOCKING`(4)/`LOCKING`(5) into `LockCurrentState` (HAP range 0-3, and HomeSpan warns "may cause device to become non-responsive" then sends it anyway), a `Moving` report publishes nothing, and a request that ends off-target is closed with `LOCK_SYNC_STATE`, which sets both states without publishing `HW_ACTION` | host-verified, 2026-12-03: host suite **246 checks / 0 failures**, 41 of them this policy; firmware compiles against it (`build-tinys3`, `app` target). The range claim is read off HomeSpan, not guessed: `components/HomeSpan/upstream/src/HomeSpan.h:787` warns and `setValFinish` transmits regardless, and `updateFlag` is set only in `loadUpdate()` (`HomeSpan.cpp:2555`), which only the HAP request path calls — that second fact is why a bus-driven `setVal()` cannot re-enter `update()` and so cannot loop back into a command. **Not measured, and it is the half that matters:** any of it at a real door. The specific things to watch, none of which any host check can answer — does an unlock actually move the bolt now, how many seconds between the `COMMAND` and the first `Moving` report (the 20 s `motionStartMs` window is an inference from BENCH's 5-15 s, not a measurement of this lock), whether the bolt reaching its target *without* any `Moving` report ever happens, and whether a Home app that watched a failed unlock stops showing `unlocking` within the request's two minutes |
| 33 | The board can be updated by air, and can then say which build it is running | The A/B machinery is inherited from ESP-IDF and was already in the tree: `with_ota_8mb.csv` gives two 3 MB app slots plus `otadata`, and one handler serves `POST /ota/firmware` and `POST /ota/littlefs` (`WebServerManager.cpp:543`, `:2563`), writing the inactive slot, setting the boot partition, rebooting unless `?skipReboot=true`. `scripts/ota-eq3.sh` is the bench entry point: build, `flash-eq3.sh --verify`, partition-size check, version check, push web then app, reboot, re-resolve the address, confirm version + slot + served asset names. The identity half is `scripts/eq3_ws.mjs`, because **no GET carries the firmware version** - `sysinfo` and `ota_info` are WebSocket only | measured on the live board 2026-12-04 with `--dry --no-build` (nothing pushed): `sysinfo.version` = `eqiva-onboarding-iphone-2026-12`, `ota_info` = running `app0`, next `app1`, so the second slot is real and reserved; the same string read out of the built image's `esp_app_desc_t` at +16, which confirms the descriptor field map (name +48, build time +80, IDF +112, digest +144); the version is the **nearest tag truncated to 31 characters** (`...-2026-12-03-6-g8c6bfca` → `eqiva-onboarding-iphone-2026-12`), so commits do not move it and tags sharing a 31-character prefix are indistinguishable; app image 1,975,968 of 3,145,728 (37 % free), web image 1,835,008 B - which, corrected 2026-12-05, is that file padded to its partition and not a measurement of how full it is; see the correction under "How a run is executed". The script's refusals both fired in anger: a stale `spiffs.bin` on the first run, and a version that had not moved on the second. **Not measured at the time of writing this row:** the push itself — whether 1,835,008 bytes of web image survive a push with BLE running under coex, what an interrupted littlefs push leaves behind (the partition is erased before the body arrives, `:2703`), whether the board keeps its address across the reboot. All three were answered later the same day by the run recorded under "Check 33, the update itself" below: the push landed, an interrupted web push really does 404 the whole UI and a re-push restores it in 4.7 s, and the board then reported the new version, the new slot and the new asset names. Whether the address survives the reboot is implied by that confirmation and has never been stated as a measurement |

| 34 | What one poll costs, and the interval answers to the UI | A status poll's session measured `total=2988 ms` with `connect=637 discover=698 subscribe=0 init=202 action=300`, and `total=5428 ms` when a scan was needed (`scan=908`): so ~2.2 s of link and ~3 s of session, of which the `STATUS_REQUEST`→`STATUS_INFO` round trip is only 100-300 ms. At `pollIntervalSec=300` that is about 1 % of the board's life, and the first session after another one pays the scan because the lock stops advertising for ~10 s after every connection. `0` means never (the worker gates on `interval != 0`). The interval is now set from the lock page, and the decision behind the field - `data/src/lib/utils/pollInterval.ts` - answers to `test/web/poll_interval_test.mjs` (34 checks): 0-65535 accepted, anything the endpoint's `uint16_t` would wrap refused, `0` explained as "read only on request", and the cost stated where the number is chosen. The endpoint itself now refuses an out-of-range value instead of silently truncating it | measured 2026-12-04 from the board's own `close/ok` session lines; host: web suites 72 checks / 0 failures. Not measured: a poll interval short enough to keep the lock awake permanently, and what any interval does to the lock's battery |
| 35 | MQTT reaches the lock both ways over the network, and a measured lock refuses position reports | The path had never run: `mqttBroker` was empty, so `MqttManager::begin()` refused and `mqtt_connected` was false. `scripts/mqtt-eq3.sh` is the bench entry point now (`configure <broker>` / `watch` / `publish` / `off`), and the broker was mosquitto 2.1.4 on the Mac, reached by the board at 10.9.1.196:1883. Measured at connect: `<id>/status online` (and the last-will `offline` firing when the board rebooted), Home Assistant discovery payloads of ~610 B arriving whole despite `buffer.size = 512` - esp-mqtt fragments an oversized publish (`mqtt_client.c:2237`), so the small buffer is not the trap it looks like - and `homekit/state 3`: the honest answer, because no BLE read had happened yet. `set_target_state 1` actuated: `MQTT asked for locked: reconciling toward it (auto-actuation off)`, `cmd=true motion=true` on the next status, `state 5` at the command and `state 1` 12 s later. Durability was the real defect: publishes attempted while the broker is unreachable are dropped (`CONFIG_MQTT_SKIP_PUBLISH_IF_DISCONNECTED=y`) and a broker restart clears retention, so nothing re-stated the position - with the broker killed the bolt was locked (`verifiedState=1`, `cmd=true motion=true`) and the retained value still said `3`. `onConnected()` now answers from the lock layer's verified observation (never from `LockManager`, which boots at `(locked, locked)` without having looked) and queues a read when the answer is stale; with the broker back 35 s later the board published `1`. The two topics that *state* a position (`set_state`, `set_current_state`) are refused while a lock is registered: publishing `1` while the bolt was verified unlocked produced `External source 3 reported new c_state: 1 t_state: 1. Overriding internal state`, re-published the claim on the state topic, and left HomeKit showing a locked bolt - the board's own verification read then failed (`scan could not start`, `peer-not-found`) and the false state simply stayed. New alongside every state message: `<id>/eqiva/status` with `verifiedState`, its age, `requestedTarget`, `batteryLow` (the lock's only battery statement, previously log-only: the wire carries no percentage), job counts and internal heap. Costs measured: esp-mqtt costs internal RAM - `internalHeapLowWater` 19,920-23,756 B with MQTT on against 39,828 B with it off - and the whole `LockManager` → `HomeKitLock` → HomeSpan `setVal()` fan-out runs on `esp_mqtt_task`, because IDF creates a task-less event loop for the client and services it from that task (`mqtt_client.c:899`, `:1069`); 2,572-2,600 words of that task's stack were still free at connect, which is why the earlier worry about the 3,584-byte system event task was wrong | measured on the live board 2026-12-04 (`eqiva-mqtt-topics-2026-12-04-di`, slot app0): transcripts `/tmp/eqiva/eq3_mqtt.log`, board log over `/ws`. **Not measured:** SSL/TLS transport, anything consuming it in Home Assistant (no HA on the bench), `batteryLow` ever being true, the custom-state topics (`lockEnableCustomState` is false), and a broker unreachable for longer than 35 s |
| 36 | Every read now says so, and the lock's one battery bit reaches the house | Three things the first HA session exposed, all measured on the live board. (a) Nothing was published on a poll that **confirmed** the position: `LockManager::syncPosition` returns early on an agreeing read, so the bridge could stay silent for hours and HA's `last_updated` meant "as of the last change" (HA drops an identical state write - `same_state = old_state.state == new_state and not force_update`, `_attr_force_update = False` in `mqtt/entity.py` - so re-sending the same number is no help either). The bridge now also takes `LOCK_SYNC_STATE`, the event the lock layer publishes per measured read changed or not, and re-publishes the diagnostics document from it; discovery names it as `json_attributes_topic`, so the attributes - and with them the timestamp - move on every read. The state number is deduplicated by content because one read arrives as both `LOCK_SYNC_STATE` and the derived `LOCK_STATE_CHANGED`. Proved with a publish counter (`mqtt_publishes` in the metrics payload): three polls at 60 s, position unchanged, `publishes` 15 -> 17 -> 19, i.e. exactly +2 per read (diagnostics + battery) and no state publish. (b) The lock's low-battery flag went nowhere: stored and logged only. It now reaches HomeKit's `StatusLowBattery` through a new `BATTERY_LOW_REPORT` event on the edge of the flag (not every read: that characteristic has EV, so every write is pushed to the paired controllers), and HA as a retained binary sensor on `<prefix>/eqiva/battery` (`LOW`/`OK`). Deliberately no battery percentage anywhere: the wire has one bit and no figure, and `BatteryLevel` is still only writable by the `B` user command, so Home app's percentage remains a number nobody measured. (c) The poll interval the page sets was not the interval in force: the worker's wait is computed from the interval at the time it started waiting, so lowering 300 s to 60 s at uptime 40 s produced the first read at the new cadence at **uptime 305 s** - the page showed 60 the whole time. `setPollInterval` now queues one status read to wake the worker; proved by setting 600 s (wake read, `age=6185 ms`) and then 300 s five seconds later: `jobs` 6 -> 7, `publishes` 20 -> 22, `age=6449 ms` - a read no 600 s tick can have produced | measured on the live board 2026-12-04 (`eqiva-mqtt-poll-wake-2026-12-04`, slot app1), broker = the owner's Home Assistant (authenticated, so all evidence is board-side: `mqtt_publishes`, `/eqiva/status` counters and `verifiedAgeMs`). **Not measured:** the battery path end to end - no flat cells on the bench, so neither `StatusLowBattery` flipping nor `batteryLow` ever being true has been observed; and the discovery `unique_id` fix (the four entities shared one, and HA's registry requires it unique per platform, so at most one tag entity could register) is read from the payload, not observed in HA |
| 37 | A bolt turned with a key is reported by the lock, and Home Assistant had been throwing away the answer for \"I do not know\" | The door was unlocked with a key, Home Assistant showed *locked* while Apple Home showed *unknown*. Reading the board settled both halves. (1) The lock does know a mechanically turned bolt: with the key turned and the motor never used, a read gave `close/ok … lock=UNLOCKED … raw=75:01:0A:00` (byte 2 low nibble `2` = Unlocked) and the owner confirmed the position now tracks key turns. (2) The disagreement was Home Assistant's: its MQTT lock's `_message_received` handles the empty payload, the `payload_reset` payload, and `elif payload in self._valid_states` with **no else branch**, so a state payload matching none of `state_locked`/`state_unlocked`/`state_jammed`/`state_locking`/`state_unlocking` is dropped and the entity keeps whatever it last believed. Discovery named 0, 1, 2, 4, 5 - so the board's `3` (HomeKit's *unknown*, a legal `LockCurrentState` and what the hardware answers while it has no position) was discarded and Home Assistant displayed a locked bolt for a position the board had disclaimed. Naming `3` as `payload_reset` is the only way to make that payload clear the entity, and it is also the truer display. (3) `Unknown` from the board is now decidable: `parseStatusInfo` maps only nibbles 1-4 (moving/unlocked/locked/opened) and anything else to Unknown, while `StatusInfo.raw` had been kept and printed nowhere - the session line now carries `raw=XX:XX:XX:XX` and `statusRaw` appears in `/eqiva/status` and in the MQTT diagnostics payload | measured on the live board 2026-12-04 (`eqiva-raw-status-2026-12-04-dir`). Before the fix: two reads ~3 min after a key turn answered `lock=UNKNOWN` with `close/ok`, `notify=3` - a successful read, so the lock itself had no position then; minutes later the same bolt read `UNLOCKED`, matching the owner's own \"it updates correctly (after a while)\". **Not established:** whether that window is the lock briefly losing track (nibble `0`) or a value this parser has no name for (nibble 5-7) - the raw field did not exist yet when those two readings were taken, so no Unknown has ever been captured with its bytes. Byte 2 also carries an unnamed bit (`0x08`) in a healthy reading, so the upper bits are known to hold something. Also unmeasured: HA's rendering of `payload_reset` is inferred from HA's source, not seen in the owner's UI - it was reported working one day later in use, and Home Assistant\"s entity update path for a changed discovery payload was not verified either |
| 38 | What the board was asked, what it wrote, and what it decided to do next are three separate facts it can name | For a request from a named actor, the only thing that may skip a `COMMAND` is `motion::alreadyAtTarget()` against a read taken inside that same authenticated session, and the board must say afterwards which of the two happened: `commandsSent` and `writesSkipped` move apart, and `lastJob.writeSkipped` names the session. A request whose first read answers `MOVING` is not finished - it is re-decided in a fresh session carrying the same request id, inside the original 120 s deadline and the original follow-up budget - while a request whose write may already have been delivered is only ever watched with reads. Request the position the lock itself just reported and `commandsSent` must stay flat while `writesSkipped` moves by one; request the opposite position and `commandsSent` must move by exactly one | host-verified 2026-12-05 (host suite **291 checks / 0 failures**; `testBoltFollowUpPolicy` holds 21 of them and fails 3 when the previous always-read behaviour is put back), TinyS3 `app` compiles against it. Five defects this closes, all found by reading the path rather than by a run: (a) the runner's `MOVING` branch promises "the caller re-reads shortly and asks **again** once the bolt is at rest", and the caller did not - its follow-up was a bare status read that could report where the bolt had got to but never put it right, so a request that had never written anything closed as `failed`; (b) that follow-up set `awaitRead`, so a poll landing in the window could retire somebody else's request; (c) a HomeKey tap on a registered lock reached the bolt only if `hkGpioControlledState` or `hkDumbSwitchMode` happened to be on - GPIO switches were gating the motor; (d) the worker re-publishes an accepted target as `LOCK_TARGET_STATE_CHANGED`, and `setTargetState`'s cached-equality return swallowed exactly the requests whose cached state already agreed with the ask, which is the key-turned case the plan names; (e) `hkDumbSwitchMode` wrote `m_currentState = m_targetState` for a lock whose position is measured, putting an unconfirmed position in front of HomeKit - that mode is now gone from the fork outright, see 39. **Measured at the board 2026-12-05**, on `eqiva-bolt-decide-2026-12-05-1-` (slot `app1`, bootId 880938609, OTA over HTTP, bolt at rest and unlocked, `autoActuation:false`): the skip half passed. `request-eq3.sh decide` asked for the position the lock itself had just read and the board answered `sends=0/skips=1 … wrote=skipped … total=5286ms`, verdict `verified` - so the cached-equality return was bypassed (cache said unlocked, the ask said unlock, and the request still reached a fresh authenticated session at the lock, `notify=3`), and that session decided no `COMMAND` at the bolt rather than at the cache. `poll` alongside it: a status read admitted nothing, closed nothing, `seq` stayed 0, `jobsRun` 2->3. **Still not measured:** that the opposite ask costs exactly one movement (`sends=` +1) - needs a witness at the door; that a re-decide really commands a bolt that has come to rest, and how long after the `MOVING` read; a HomeKey tap at all (no reader: `nfcReaderType:3`); and what Apple Home and Home Assistant show while a request is being re-decided. What has to be watched - that a re-decide really commands a bolt that has come to rest and how many seconds after the `MOVING` read it does it, that `decide` costs no motor sound, that the witnessed opposite request shows `sends=` +1 and one movement, and what Apple Home and Home Assistant display while a request is being re-decided. Bench entries: `request-eq3.sh decide` (safe half, no bolt gate - passed on the live board) and `one <l|u>` (the movement half, with a witness), both now printing `wrote=… sends=…/skips=…` |
| 39 | The fork cannot report a position no hardware confirmed, because it has no knob that says "the state is its own truth" | `hkDumbSwitchMode` (upstream's "dumb switch": the HomeKit lock service is a facade with no bolt behind it) must not be reachable from this fork's config surface, must not appear in the field table, and must not decide whether a bolt is asked to move | removed from the fork 2026-12-05, off `main/LockManager.cpp`, not off a run. Why it exists upstream: that board is an NFC HomeKey **reader**, so its lock service has no bolt and "don't validate the state against hardware" is the right answer; it is `HK_DUMB_SWITCH_MODE true` in `main/include/defaults.h`, with the same `true` inherited here. What carried it, all now deleted: the default macro, the `actions_config_t` member, the `kConfigFields` entry (`kFieldCount` 97 -> 96), the `hkDumbSwitchMode` type in `data/src/lib/types/api.ts`, the whole "Dummy" panel in `AppActions.svelte` (its momentary controls stay, under a "Momentary" heading), and the `HW_ACTION` dummy branch in `setTargetState` - the branch that also set `m_currentState = m_targetState`. **One real behaviour change, for GPIO-only users:** `startMomentaryTimerIfNeeded` let this flag bypass its own "no action pin" gate (`(gpioActionMomentaryEnabled \| gpioActionPin) == 255`), so a board with `gpioActionPin: 255` could run the momentary re-lock on the *state* alone; the timer now runs only when an action pin is configured. Likewise a HomeKey tap now publishes `HW_ACTION` only if `hkGpioControlledState`, where dumb mode used to publish it unconditionally. **Was it live here:** no - `GET /config?type=actions` on the bench board answered `hkDumbSwitchMode: false`, `gpioActionPin: 255`, `hkGpioControlledState: true`, `gpioActionMomentaryEnabled: 0`, `nfcReaderType: 3` (none), so neither fabrication path ran on this board and this removal closes a latent defect, not one that fired here; it also means **not measured**: the removed paths were never exercised, so their absence cannot be shown by a run, only by their absence from the source. **Mixed-version behaviour, read from the source and not run:** the key survives in the stored NVS blob until the actions section is next written - `findField` has no entry for it, so it is skipped - and a stale web bundle that still posts it is refused up front by `validateRequest` (`"hkDumbSwitchMode" is not a valid configuration key`), not applied and not ignored. TinyS3 `app` builds and the host suite is unchanged at 291 checks / 0 failures |
| 40 | A battery change at the door: one request either reaches a terminal position or says why it cannot, no opposite `COMMAND` is written for one person's presses, and a board restart names its reason over the network | **measured 2026-12-05, owner-swap plus a witnessed second swap, and it fails on all three clauses.** Sequence, from `/tmp/eqiva/ws_battery_watch.log` (board log over `/ws`) and `/tmp/eqiva/both_directions.log`: cells out → `scan/peer-not-found` twice, `connect to 00:1a:22:18:44:e2 within 1500 ms failed: timeout`, 9 scan passes, with the worker still alive (`jobsRun` advancing) — so neither the `radio-unavailable` latch nor `connect could not start: no-memory` was involved at that point. Cells in, then presses from HomeKit and from HTTP. **What the lock answered:** every read of STATUS_INFO was `75:01:00:00` → position `Unknown`, for over 20 minutes; `STATUS_CHANGED (0x05)` appeared **twice** in the whole capture. **What the board did with it:** 8 `COMMAND`s written, 4 LOCK and 4 UNLOCK, each one logged `COMMAND … sent from UNKNOWN`, because `motion::alreadyAtTarget(cmd, Unknown)` is false; 33 sessions, of which 25 were plain reads (`close/ok`) and 5 ended `command/actuation-failed` or `command/timeout` after holding the single worker for `total=60,851–67,395 ms`. `Request #2: superseded`, and `#1`, `#3`, `#4` all `expired` at the 120 s deadline. That is the outage the owner saw: no press ever settles, and a reboot clears the queue and the request record, which is exactly why it "started working normally" afterwards. **Not established:** whether the bolt physically travelled at all — the owner was not at the door, and the inference that it did not rests on the two `STATUS_CHANGED` reports and the position still `Unknown` a quarter of hour later. **A comparison that rules two theories out:** the session at 08:21:15, just after the *first* swap, did move the bolt — `cmd=1 motion=1 action=12499 ms notify=100 raw=75:81:0B:00` → `Locked`. It polled *faster* (8 reads/s) than the failures (5.6/s), so read rate is not the cause, and `batteryLow` was set in the answer of the session that worked and clear in the ones that did not. What differs is the lock: after the second swap no command has moved it, in either direction, which points at the lock needing a manual turn to re-home — **not tested, and it is the first thing to test at the door.** **Separate fault found in the same capture: the board rebooted itself three times** (08:20:37, noticed by the owner; 09:02:16 and 09:06:21, inside the capture), each time mid-session while watching a commanded bolt, 3.7 s after its last log line, with no WARN or ERROR anywhere before it, and nothing over the network saying why. See the Memory table: the same boot's internal low water went 39,828 B → 13,620 B, and the next boot reached 1,068 B. **Diagnostics landed with this row** (compiled, not yet pushed to the board): `esp_reset_reason()` as a token on `/eqiva/status` (`resetReason`, `resetUnexpected`) and in the `sysinfo` frame (`reset_reason`, `reset_unexpected`) plus the boot log line, because the `/ws` backlog does not exist until the web server is up and cannot carry that line; `bleHostUp` (the latched `hostUp()` in `runner.cpp`, which nothing clears — `Runner::startHost()` runs once at `EqivaController.cpp:150`), `jobQueueBacklog` (`uxQueueMessagesWaiting`, depth 8, the one reason `enqueueReconcile` refuses a press) and `lastJobAgeMs` on `/eqiva/status`; a `position=` line for every STATUS_INFO instead of only the session's last one; and `heap=`/`low=` on the session summary line with an error below 8,192 B. `scripts/_eq3.sh` prints `host=`, `queue=`, `age=`, `boot=` and `reset=`. **Still open, and deliberately not changed by this row:** the policy — a bounded `Unknown` streak instead of a 60 s deadline-decided watch, real spacing between `STATUS_REQUEST`s, and never answering an in-flight `COMMAND` with the opposite one. PLAN 1U/2U stay open until the lock is re-homed and one clean request in each direction is seen |
**Check 33, the update itself, 2026-12-04.** It landed: the board now answers
`sysinfo.version` = `eqiva-bolt-motion-2026-12-04-di`, running `app1`, uptime back to
seconds, and serves the new bundle (`index-CSJtlKIT.js` et al, matched against
`data/dist`). Three things the dry run could not have found:

- **The push died at 5.07 s with `408 / "Server closed this connection"`, and the
  client caused it.** `--expect100-timeout 5` in the script: curl sends
  `Expect: 100-continue` for bodies over ~1 KB, this board never answers `100`, and
  esp-httpd treats the stalled header read as a request timeout (`httpd_parse.c:526`
  → `httpd_txrx.c:473`), so the request was never parsed — 131,072 B sat in the socket
  and nothing on the board changed. Same file, one minute apart:
  `http=408 t=5.07 s up=131,072` versus `http=200 t=8.43 s up=1,975,968` with
  `-H 'Expect:'`. A header-level rejection is provably harmless: the littlefs erase
  happens in the async task, after parsing.
- **The second failure was the board's socket pool.** With `max_open_sockets = 4` and
  `lru_purge_enable = true` (`WebServerManager.cpp:286-290`), and with this board
  holding WebSocket clients in that pool ("Removed WebSocket client fd=54, remaining:
  3" in its own log), an upload was reaped mid-body: `httpd_sock_err: error in recv :
  104` (peer reset) at a **fixed 5,592 bytes** for both image types, and the handler's
  own `{"type":"ota_status","error":"Receive error","bytes_written":5592}`. Plain
  curl alone succeeds; the script, which probes `/ws` first, failed twice and
  succeeded on the third try after 20 s gaps. So the script retries, and
  `eq3_ws.mjs` now waits for the close handshake instead of exiting with the socket
  open. `node scripts/eq3_wslog.mjs <host> 30` is the instrument that shows any of
  this without a serial console — the board streams its own log over `/ws`.
- **A half-received web image really does take the UI with it.** After one such
  abort, `GET /` and `/assets/…` answered **404** while every JSON endpoint kept
  working, and a 2 KB junk body is enough to do it (`{"success":false,"error":"LittleFS
  remount failed after OTA"}`). Recovery is one more push: 1,835,008 B in **4.7 s**,
  UI back. The app half is gentler by construction — `esp_ota_abort`, no boot-target
  change. Consequence for the door: the web push is the cliff, and the mitigation is a
  successful re-push (or an image that fits with room to spare), not caution.

A fourth push attempt on the same day failed three times in a row, in 0.19 s, with
`up=138,072 B` and the board logging `Starting OTA task` then `error in recv : 104` -
i.e. the client gave up first. What curl saw was not HTTP at all (`Received HTTP/0.9`),
and the board's log for the same second contains `httpd_ws_send_frame_async: Failed to
send WS header` and a WebSocket client being removed on an fd that had just been
re-established. Mechanism **not established**; the correlation is that the server runs
4 sockets with `lru_purge_enable` while WebSocket clients are attached and broadcasting
every second. Testable in one move: close the board's web page and push again.

**Check 40, same morning, and the lock half of it is now explained.** The lock's
refusal to name a position has a rule: after the cells go back in it names nothing
until the bolt has travelled **both** directions — owner's observation at the door,
and the new per-session position counts say the same thing. Six command sessions of
a deliberate alternating run: every `LOCK` reported `Moving` for about 2 s
(`unknown=316–329, moving=7–10`) and never a terminal position; every `UNLOCK`
reported no motion at all (`unknown=331–333, moving=0`). Once one travel in each
direction had happened, named positions appeared and requests ended
`verdict=verified` — `locked` (`close/ok lock=3`) and `unlocked`
(`raw=75:01:0A:00`, `total=10623 ms`, `motion=1`) — the first verified verdicts in
either direction on this board since the battery change, 4 commands, 0 skipped
writes. **Unexplained and worth a look:** why `LOCK` started motions and `UNLOCK`
did not, before calibration.

**The resets are crashes.** From the running board itself: `resetReason=panic`,
`resetUnexpected=true` — not the supply, not a watchdog. The internal-RAM path was
measured as an A/B on a single boot, with my `/ws` log client as the only variable:
26,204 B floor at boot with no client → 16,072 B after the first command session
(the NimBLE pools, allocated on first use) → **6,784 B** with one client attached.
A later boot bottomed at 1,612 B, and a DEBUG boot at 468 B. At that depth NimBLE
itself refused: `ble_gap_disc_ext_validate rc=15`, `scan could not start`, then
`00:1a:22:18:44:e2 not seen within 10000 ms over 0 scan passes`. Panic under failed
allocation is the standing hypothesis and **not proven**: the backtrace still goes
only to the console, and there is no cable on this board, which is exactly what has
to be fixed next. One thing learned the hard way while measuring it: logging every
STATUS_INFO answer put ~330 frames per session on the same socket that was already
costing the radio its heap, so the per-read line is gone — a session now logs one
`positions this session: unknown=… moving=…` summary plus a line each time the
position changes. Still open from this check: the session policy (a bounded
`Unknown` streak; one press can currently stack up to six follow-up re-decides, and
the run above produced six 60 s command sessions inside nine minutes), the
internal-RAM path, and a crash report that survives without a cable.

Rollback's confirm decision was taken automatically as expected: the new image booted
and was marked valid without being asked, because `verifyOta()` is arduino-esp32's weak
`return true`. So the fallback covers a corrupt image only — still untested against a
functionally broken one. Also measured: the version string carries `-dirty` because
`dependencies.lock` is rewritten by every build, and the tag
`eqiva-bolt-motion-2026-12-04` is 26 characters, which is why it survives the 31-byte
field intact while `eqiva-onboarding-iphone-2026-12-03` did not.

**Same run, mechanism established for the failure:** the link then shipped pointed at `http://<board-ip>/`, which a phone on the setup access point cannot open - the board does not forward between its interfaces and does not NAT between the two subnets, so the page never loaded, nothing ever asked the board to finish, and the access point stayed up (owner: the AP was still active and the iPhone did not migrate). Seen from the other side as well: after a **manual** switch to the home network the same link loaded and its `POST /setup/finish` was refused 409. Which condition refused is read off the code, not measured - no console was attached to that build: the gate then required `Host:` to equal the access point's address, and a phone already on the home network sends a home-network `Host:`. `captiveHandoffDone` was known true by then, because the save itself sets it. The link is back on the access point's address. Instrumentation for the next run: the finish handler logs `host=`, `lan=`, `ap=`, mode and AP clients plus the reason for any refusal, and the connectivity probe is logged on every change of answer, so "did iOS re-probe after the access point died" is now observable.

**Door test after check 22:** The pairing page jumped to `/go` before the lock
beeped. The board rebooted with `registered:true`, `pendingPairing:true`,
`credentialConfirmed:false` and no assigned user ID. The status handler had
treated the staged record as success. `/go` and its countdown are removed.
Re-test: a pending or failed attempt must stay on the pairing page with the AP
up. A confirmed credential saved by the pairing worker shows the dashboard link
on that page; the board restarts only when that page asks it to (check 23). The
pink hand-off button was later replaced by the two landing pages, so the Safari
step is one text link in each.

**Superseded by check 23:** the ending described in checks 20, 21 and 22 - "the
registration closes the access point and restarts the board" - is no longer what the
code does. A status `GET` scheduled that teardown, which meant any poll could reboot
the board before the page holding the result had an address to go to. The ending is
now one explicit request from the browser.

## Stage timings to collect

Per action (`status`, `lock`, `unlock`, `pair`), 20 runs each, all with Wi-Fi
associated: scan / connect / discover / subscribe / sessionInit / action /
close / total, plus BLE and Wi-Fi RSSI. Record median, p95 and worst, and the
stage each failure happened in.

For `lock`/`unlock` the `action` column now covers read + decide + move + watch, so
it is expected to be seconds-to-minute scale, not the 1.5-7.5 s of earlier runs: a
short `action` figure on an actuation row means the session ended before the bolt
had a chance to start, which is what the old code did wrong. Record beside it
whether the session reported `cmd=` and `motion=`, and - if you can see the bolt -
the delay between the `COMMAND` log line and the bolt actually starting. That
delay is the one number the 20 s `motionStartMs` window is standing on.

| Action | n | scan | connect | discover | subscribe | init | action | close | total | failures by stage |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| status | | | | | | | | | | |
| lock | | | | | | | | | | |
| unlock | | | | | | | | | | |
| pair | | | | | | | | | | |

## Connection strategy comparison

Same sequence, three configurations, as the brief requires:

| Configuration | Median total | Internal heap low water | Leak over 100 runs | Result |
| --- | --- | --- | --- | --- |
| short session, Wi-Fi associated | | | | not run |
| persistent connection held | | | | not run |
| short session, Wi-Fi temporarily off | | | | not run |
| pairing from a phone, board in access-point mode | | | | not run — this is the Wi-Fi/BLE coexistence case the portal pairing depends on, and it has never been measured. Compare against the first row with the same lock at the same distance |

## Memory

Reported by `/eqiva/status` under `memory`: internal free, largest internal
block, internal low water since boot, and the BLE worker's minimum free stack.
All values are bytes on ESP-IDF — including the stack, whose field used to be
called `workerStackFreeWords` and is now `workerStackFreeBytes`, because
`uxTaskGetStackHighWaterMark()` returns bytes there. The worker stack is 16,384
bytes. A milestone is only closed if the low water does not fall between runs and
the worker never drops below 1 KiB free.

| Point in sequence | internal free | largest block | low water | worker stack free |
| --- | --- | --- | --- | --- |
| TinyS3 boot, Wi-Fi associated, before registration (second LAN check) | 69,227 B | 31,744 B | 39,828 B | 12,796 B |
| TinyS3 after one full session that failed at scan (pair, 5002 ms) | 67,519 B | 31,744 B | 39,828 B | 12,324 B |
| TinyS3 same, sampled repeatedly around that session | 67,495–67,599 B | 31,744 B | 39,828 B | 11,880–12,740 B |
| TinyS3 with a registered lock, 43 samples across registration, status reads and both actuations | 63,023–66,247 B | 31,744 B | 39,828 B | 11,636–11,876 B |
| TinyS3 2026-12-05, fresh boot, first sample after Wi-Fi/MQTT were up | 49,591 B | 31,744 B | 39,828 B | 12,008 B |
| TinyS3 2026-12-05, same boot, samples around sessions that watched a commanded bolt for 60 s | 53,071–56,967 B | 27,648–29,696 B | 13,620 B | 11,476–11,516 B |
| TinyS3 2026-12-05, next boot (`bootId 2134232425`), 2 s sampler over a connect timeout and one 62 s command watch | 47,235–57,075 B | 27,648–29,696 B | **1,068 B** | 11,516–12,012 B |
| after 100 sessions | | | | |
| after 5 min soak with polling | | | | |

The since-boot low water did not move across the first session, and the largest
internal block stayed at 31,744 B, so the NimBLE host's pools were allocated
before the sample rather than during a session. It also stayed at 39,828 B across
the whole registered-lock set above — 43 samples spanning ten sessions including
two that held the link for 9.8 s and 18.5 s — which is a second, stronger data
point in the same direction. Still not a leak verdict: the 100-run row is what
closes it. Free heap bottomed at 63,023 B and the worker never used more than
4,748 B of its 16,384 B stack.

**That stability did not survive 2026-12-05.** The "low water does not fall
between runs" condition of the milestone broke on the live board: the same boot
that began at a 39,828 B low water was later reading 13,620 B, and the following
boot reached **1,068 B** of internal RAM, within three minutes and six sessions of
coming up. 2 s sampling never caught free heap below 47 KB, so whatever takes that
much internal RAM holds it for less than the sample interval — which is also the
shape of the reboots in check 40: they arrive with no warning line at all. The two
figures in one line are sampled one after the other, not atomically, which is how
`internalFree 55,431 B` and `internalLargestBlock 393,216 B` appeared together in
one answer; read them as a pair only when `largest <= free`. Two things are now
measured per session, because the ratchet alone cannot say who moved it: the
session summary line carries `heap=` and `low=`, and an error is logged when the
boot's low water has fallen below 8,192 B.

## Lock battery

Idle current and the battery drain across an idle period versus a 300 s polling
period, with the lock firmware version recorded next to each figure.
