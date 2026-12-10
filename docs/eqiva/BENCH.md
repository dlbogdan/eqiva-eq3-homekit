# Milestone 1 bench plan and results

Bench observations through check 41. Use [FIELD.md](FIELD.md) for the procedure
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
- TinyS3's web image is padded to the size of its partition - 1,835,008 bytes until
  2026-12-06, 917,504 B since `with_ota_8mb.csv` was rebalanced. Either way its byte
  length measures transfer size, not filesystem use: the bundle inside it is 165,901 B
  in 6 files. Since 2026-12-06 the default push sends only the files whose SHA-256
  differs (`GET /eqiva/webassets`, then `POST /ota/file?path=…`, each written to
  `<path>.part` and renamed into place); `--full-web` still rewrites the partition, and
  that route still erases it before the upload completes, which is how a push can leave
  the UI unavailable. Per-file pushing has not been measured on a board yet;
  `scripts/webassets-eq3.sh` answers the question without pushing (digest of the board
  vs digest of `data/dist`, then the per-file verdict), and it exits 0/1/2 so a run can
  use it as a precondition.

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
| 33 | The board can be updated by air, and can then say which build it is running | The A/B machinery is inherited from ESP-IDF and was already in the tree: `with_ota_8mb.csv` gives two 3 MB app slots plus `otadata`, and one handler serves `POST /ota/firmware` and `POST /ota/littlefs` (`WebServerManager.cpp:543`, `:2563`), writing the inactive slot, setting the boot partition, rebooting unless `?skipReboot=true`. `scripts/ota-eq3.sh` is the bench entry point: build, `flash-eq3.sh --verify`, partition-size check, version check, push web then app, reboot, re-resolve the address, confirm version + slot + served asset names. The identity half is `scripts/eq3_ws.mjs`, because **no GET carries the firmware version** - `sysinfo` and `ota_info` are WebSocket only | measured on the live board 2026-12-04 with `--dry --no-build` (nothing pushed): `sysinfo.version` = `eqiva-onboarding-iphone-2026-12`, `ota_info` = running `app0`, next `app1`, so the second slot is real and reserved; the same string read out of the built image's `esp_app_desc_t` at +16, which confirms the descriptor field map (name +48, build time +80, IDF +112, digest +144); the version is the **nearest tag truncated to 31 characters** (`...-2026-12-03-6-g8c6bfca` → `eqiva-onboarding-iphone-2026-12`), so commits do not move it and tags sharing a 31-character prefix are indistinguishable; app image 1,975,968 of 3,145,728 (37 % free), web image 1,835,008 B - which, corrected 2026-12-05, is that file padded to its partition and not a measurement of how full it is; see the correction under "How a run is executed". The script's refusals both fired in anger: a stale `spiffs.bin` on the first run, and a version that had not moved on the second. **Not measured at the time of writing this row:** the push itself — whether 1,835,008 bytes of web image survive a push with BLE running under coex, what an interrupted littlefs push leaves behind (the partition is erased before the body arrives, `:2703`), whether the board keeps its address across the reboot. All three were answered later the same day by the run recorded under "Check 33, the update itself" below: the push landed, an interrupted web push really does 404 the whole UI and a re-push restores it in 4.7 s, and the board then reported the new version, the new slot and the new asset names. Whether the address survives the reboot is implied by that confirmation and has never been stated as a measurement — **now stated, on the classic board 2026-12-09**: `ota-eq3.sh --target pico32` pushed 1,860,528 B, the board answered `Update Complete`, came back at the **same** `10.9.30.65`, and `ota_info` moved from running `app0` to running `app1`; the per-file web push correctly sent nothing (digest `d8f90c018caaa97f…` over 6 files unchanged) and confirmed the served bundle. Two caveats that weaken the network path as evidence: an uncommitted tree reports the **same** 31-character version as the tagged build (`git describe` truncation ate `-g0c9cd29`), so the script's version refusal had to be waived; and `built=` in the app descriptor is the configure step's stamp, so an incremental build leaves it stale (that image's mtime was 16:42, its descriptor said 16:01:15). The fingerprint that does not lie is `esp_app_get_description()->elf_sha256` (`f5152276fdcab6c9…`), which the boot banner prints as `ELF file SHA256: f5152276f...`. **And a cable trap this opened:** `flash_args` lists `0x19000 ota_data_initial.bin` but `flash-eq3.sh` wrote only the app and littlefs, so after any OTA has moved the boot target to app1, the next cable run writes app0, leaves otadata on app1, verifies every write, and reports success while the board keeps running the image it replaced. `flash-eq3.sh` now writes `ota_data_initial.bin` whenever it writes the app. Not measured: an interrupted *firmware* push, and an OTA push to the classic board while a BLE session is in flight |.

| 34 | What one poll costs, and the interval answers to the UI | A status poll's session measured `total=2988 ms` with `connect=637 discover=698 subscribe=0 init=202 action=300`, and `total=5428 ms` when a scan was needed (`scan=908`): so ~2.2 s of link and ~3 s of session, of which the `STATUS_REQUEST`→`STATUS_INFO` round trip is only 100-300 ms. At `pollIntervalSec=300` that is about 1 % of the board's life, and the first session after another one pays the scan because the lock stops advertising for ~10 s after every connection. `0` means never (the worker gates on `interval != 0`). The interval is now set from the lock page, and the decision behind the field - `data/src/lib/utils/pollInterval.ts` - answers to `test/web/poll_interval_test.mjs` (34 checks): 0-65535 accepted, anything the endpoint's `uint16_t` would wrap refused, `0` explained as "read only on request", and the cost stated where the number is chosen. The endpoint itself now refuses an out-of-range value instead of silently truncating it | measured 2026-12-04 from the board's own `close/ok` session lines; host: web suites 72 checks / 0 failures. Not measured: a poll interval short enough to keep the lock awake permanently, and what any interval does to the lock's battery |
| 35 | MQTT reaches the lock both ways over the network, and a measured lock refuses position reports | The path had never run: `mqttBroker` was empty, so `MqttManager::begin()` refused and `mqtt_connected` was false. `scripts/mqtt-eq3.sh` is the bench entry point now (`configure <broker>` / `watch` / `publish` / `off`), and the broker was mosquitto 2.1.4 on the Mac, reached by the board at 10.9.1.196:1883. Measured at connect: `<id>/status online` (and the last-will `offline` firing when the board rebooted), Home Assistant discovery payloads of ~610 B arriving whole despite `buffer.size = 512` - esp-mqtt fragments an oversized publish (`mqtt_client.c:2237`), so the small buffer is not the trap it looks like - and `homekit/state 3`: the honest answer, because no BLE read had happened yet. `set_target_state 1` actuated: `MQTT asked for locked: reconciling toward it (auto-actuation off)`, `cmd=true motion=true` on the next status, `state 5` at the command and `state 1` 12 s later. Durability was the real defect: publishes attempted while the broker is unreachable are dropped (`CONFIG_MQTT_SKIP_PUBLISH_IF_DISCONNECTED=y`) and a broker restart clears retention, so nothing re-stated the position - with the broker killed the bolt was locked (`verifiedState=1`, `cmd=true motion=true`) and the retained value still said `3`. `onConnected()` now answers from the lock layer's verified observation (never from `LockManager`, which boots at `(locked, locked)` without having looked) and queues a read when the answer is stale; with the broker back 35 s later the board published `1`. The two topics that *state* a position (`set_state`, `set_current_state`) are refused while a lock is registered: publishing `1` while the bolt was verified unlocked produced `External source 3 reported new c_state: 1 t_state: 1. Overriding internal state`, re-published the claim on the state topic, and left HomeKit showing a locked bolt - the board's own verification read then failed (`scan could not start`, `peer-not-found`) and the false state simply stayed. New alongside every state message: `<id>/eqiva/status` with `verifiedState`, its age, `requestedTarget`, `batteryLow` (the lock's only battery statement, previously log-only: the wire carries no percentage), job counts and internal heap. Costs measured: esp-mqtt costs internal RAM - `internalHeapLowWater` 19,920-23,756 B with MQTT on against 39,828 B with it off - and the whole `LockManager` → `HomeKitLock` → HomeSpan `setVal()` fan-out runs on `esp_mqtt_task`, because IDF creates a task-less event loop for the client and services it from that task (`mqtt_client.c:899`, `:1069`); 2,572-2,600 words of that task's stack were still free at connect, which is why the earlier worry about the 3,584-byte system event task was wrong | measured on the live board 2026-12-04 (`eqiva-mqtt-topics-2026-12-04-di`, slot app0): transcripts `/tmp/eqiva/eq3_mqtt.log`, board log over `/ws`. **Not measured:** SSL/TLS transport, anything consuming it in Home Assistant (no HA on the bench), `batteryLow` ever being true, the custom-state topics (`lockEnableCustomState` is false), and a broker unreachable for longer than 35 s |
| 36 | Every read now says so, and the lock's one battery bit reaches the house | Three things the first HA session exposed, all measured on the live board. (a) Nothing was published on a poll that **confirmed** the position: `LockManager::syncPosition` returns early on an agreeing read, so the bridge could stay silent for hours and HA's `last_updated` meant "as of the last change" (HA drops an identical state write - `same_state = old_state.state == new_state and not force_update`, `_attr_force_update = False` in `mqtt/entity.py` - so re-sending the same number is no help either). The bridge now also takes `LOCK_SYNC_STATE`, the event the lock layer publishes per measured read changed or not, and re-publishes the diagnostics document from it; discovery names it as `json_attributes_topic`, so the attributes - and with them the timestamp - move on every read. The state number is deduplicated by content because one read arrives as both `LOCK_SYNC_STATE` and the derived `LOCK_STATE_CHANGED`. Proved with a publish counter (`mqtt_publishes` in the metrics payload): three polls at 60 s, position unchanged, `publishes` 15 -> 17 -> 19, i.e. exactly +2 per read (diagnostics + battery) and no state publish. (b) The lock's low-battery flag went nowhere: stored and logged only. It now reaches HomeKit's `StatusLowBattery` through a new `BATTERY_LOW_REPORT` event on the edge of the flag (not every read: that characteristic has EV, so every write is pushed to the paired controllers), and HA as a retained binary sensor on `<prefix>/eqiva/battery` (`LOW`/`OK`). Deliberately no battery percentage anywhere: the wire has one bit and no figure, and `BatteryLevel` is still only writable by the `B` user command, so Home app's percentage remains a number nobody measured. (c) The poll interval the page sets was not the interval in force: the worker's wait is computed from the interval at the time it started waiting, so lowering 300 s to 60 s at uptime 40 s produced the first read at the new cadence at **uptime 305 s** - the page showed 60 the whole time. `setPollInterval` now queues one status read to wake the worker; proved by setting 600 s (wake read, `age=6185 ms`) and then 300 s five seconds later: `jobs` 6 -> 7, `publishes` 20 -> 22, `age=6449 ms` - a read no 600 s tick can have produced | measured on the live board 2026-12-04 (`eqiva-mqtt-poll-wake-2026-12-04`, slot app1), broker = the owner's Home Assistant (authenticated, so all evidence is board-side: `mqtt_publishes`, `/eqiva/status` counters and `verifiedAgeMs`). **Not measured:** the battery path end to end - no flat cells on the bench, so neither `StatusLowBattery` flipping nor `batteryLow` ever being true has been observed; and the discovery `unique_id` fix (the four entities shared one, and HA's registry requires it unique per platform, so at most one tag entity could register) is read from the payload, not observed in HA |
| 37 | A bolt turned with a key is reported by the lock, and Home Assistant had been throwing away the answer for \"I do not know\" | The door was unlocked with a key, Home Assistant showed *locked* while Apple Home showed *unknown*. Reading the board settled both halves. (1) The lock does know a mechanically turned bolt: with the key turned and the motor never used, a read gave `close/ok … lock=UNLOCKED … raw=75:01:0A:00` (byte 2 low nibble `2` = Unlocked) and the owner confirmed the position now tracks key turns. (2) The disagreement was Home Assistant's: its MQTT lock's `_message_received` handles the empty payload, the `payload_reset` payload, and `elif payload in self._valid_states` with **no else branch**, so a state payload matching none of `state_locked`/`state_unlocked`/`state_jammed`/`state_locking`/`state_unlocking` is dropped and the entity keeps whatever it last believed. Discovery named 0, 1, 2, 4, 5 - so the board's `3` (HomeKit's *unknown*, a legal `LockCurrentState` and what the hardware answers while it has no position) was discarded and Home Assistant displayed a locked bolt for a position the board had disclaimed. Naming `3` as `payload_reset` is the only way to make that payload clear the entity, and it is also the truer display. (3) `Unknown` from the board is now decidable: `parseStatusInfo` maps only nibbles 1-4 (moving/unlocked/locked/opened) and anything else to Unknown, while `StatusInfo.raw` had been kept and printed nowhere - the session line now carries `raw=XX:XX:XX:XX` and `statusRaw` appears in `/eqiva/status` and in the MQTT diagnostics payload | measured on the live board 2026-12-04 (`eqiva-raw-status-2026-12-04-dir`). Before the fix: two reads ~3 min after a key turn answered `lock=UNKNOWN` with `close/ok`, `notify=3` - a successful read, so the lock itself had no position then; minutes later the same bolt read `UNLOCKED`, matching the owner's own \"it updates correctly (after a while)\". **Not established:** whether that window is the lock briefly losing track (nibble `0`) or a value this parser has no name for (nibble 5-7) - the raw field did not exist yet when those two readings were taken, so no Unknown has ever been captured with its bytes. Byte 2 also carries an unnamed bit (`0x08`) in a healthy reading, so the upper bits are known to hold something. Also unmeasured: HA's rendering of `payload_reset` is inferred from HA's source, not seen in the owner's UI - it was reported working one day later in use, and Home Assistant\"s entity update path for a changed discovery payload was not verified either |
| 38 | What the board was asked, what it wrote, and what it decided to do next are three separate facts it can name | For a request from a named actor, the only thing that may skip a `COMMAND` is `motion::alreadyAtTarget()` against a read taken inside that same authenticated session, and the board must say afterwards which of the two happened: `commandsSent` and `writesSkipped` move apart, and `lastJob.writeSkipped` names the session. A request whose first read answers `MOVING` is not finished - it is re-decided in a fresh session carrying the same request id, inside the original 120 s deadline and the original follow-up budget - while a request whose write may already have been delivered is only ever watched with reads. Request the position the lock itself just reported and `commandsSent` must stay flat while `writesSkipped` moves by one; request the opposite position and `commandsSent` must move by exactly one | host-verified 2026-12-05 (host suite **291 checks / 0 failures**; `testBoltFollowUpPolicy` holds 21 of them and fails 3 when the previous always-read behaviour is put back), TinyS3 `app` compiles against it. Five defects this closes, all found by reading the path rather than by a run: (a) the runner's `MOVING` branch promises "the caller re-reads shortly and asks **again** once the bolt is at rest", and the caller did not - its follow-up was a bare status read that could report where the bolt had got to but never put it right, so a request that had never written anything closed as `failed`; (b) that follow-up set `awaitRead`, so a poll landing in the window could retire somebody else's request; (c) a HomeKey tap on a registered lock reached the bolt only if `hkGpioControlledState` or `hkDumbSwitchMode` happened to be on - GPIO switches were gating the motor; (d) the worker re-publishes an accepted target as `LOCK_TARGET_STATE_CHANGED`, and `setTargetState`'s cached-equality return swallowed exactly the requests whose cached state already agreed with the ask, which is the key-turned case the plan names; (e) `hkDumbSwitchMode` wrote `m_currentState = m_targetState` for a lock whose position is measured, putting an unconfirmed position in front of HomeKit - that mode is now gone from the fork outright, see 39. **Measured at the board 2026-12-05**, on `eqiva-bolt-decide-2026-12-05-1-` (slot `app1`, bootId 880938609, OTA over HTTP, bolt at rest and unlocked, `autoActuation:false`): the skip half passed. `request-eq3.sh decide` asked for the position the lock itself had just read and the board answered `sends=0/skips=1 … wrote=skipped … total=5286ms`, verdict `verified` - so the cached-equality return was bypassed (cache said unlocked, the ask said unlock, and the request still reached a fresh authenticated session at the lock, `notify=3`), and that session decided no `COMMAND` at the bolt rather than at the cache. `poll` alongside it: a status read admitted nothing, closed nothing, `seq` stayed 0, `jobsRun` 2->3. **Still not measured:** that the opposite ask costs exactly one movement (`sends=` +1) - needs a witness at the door; that a re-decide really commands a bolt that has come to rest, and how long after the `MOVING` read; a HomeKey tap at all (no reader: `nfcReaderType:3`); and what Apple Home and Home Assistant show while a request is being re-decided. What has to be watched - that a re-decide really commands a bolt that has come to rest and how many seconds after the `MOVING` read it does it, that `decide` costs no motor sound, that the witnessed opposite request shows `sends=` +1 and one movement, and what Apple Home and Home Assistant display while a request is being re-decided. Bench entries: `request-eq3.sh decide` (safe half, no bolt gate - passed on the live board) and `one <l|u>` (the movement half, with a witness), both now printing `wrote=… sends=…/skips=…` |
| 39 | The fork cannot report a position no hardware confirmed, because it has no knob that says "the state is its own truth" | `hkDumbSwitchMode` (upstream's "dumb switch": the HomeKit lock service is a facade with no bolt behind it) must not be reachable from this fork's config surface, must not appear in the field table, and must not decide whether a bolt is asked to move | removed from the fork 2026-12-05, off `main/LockManager.cpp`, not off a run. Why it exists upstream: that board is an NFC HomeKey **reader**, so its lock service has no bolt and "don't validate the state against hardware" is the right answer; it is `HK_DUMB_SWITCH_MODE true` in `main/include/defaults.h`, with the same `true` inherited here. What carried it, all now deleted: the default macro, the `actions_config_t` member, the `kConfigFields` entry (`kFieldCount` 97 -> 96), the `hkDumbSwitchMode` type in `data/src/lib/types/api.ts`, the whole "Dummy" panel in `AppActions.svelte` (its momentary controls stay, under a "Momentary" heading), and the `HW_ACTION` dummy branch in `setTargetState` - the branch that also set `m_currentState = m_targetState`. **One real behaviour change, for GPIO-only users:** `startMomentaryTimerIfNeeded` let this flag bypass its own "no action pin" gate (`(gpioActionMomentaryEnabled \| gpioActionPin) == 255`), so a board with `gpioActionPin: 255` could run the momentary re-lock on the *state* alone; the timer now runs only when an action pin is configured. Likewise a HomeKey tap now publishes `HW_ACTION` only if `hkGpioControlledState`, where dumb mode used to publish it unconditionally. **Was it live here:** no - `GET /config?type=actions` on the bench board answered `hkDumbSwitchMode: false`, `gpioActionPin: 255`, `hkGpioControlledState: true`, `gpioActionMomentaryEnabled: 0`, `nfcReaderType: 3` (none), so neither fabrication path ran on this board and this removal closes a latent defect, not one that fired here; it also means **not measured**: the removed paths were never exercised, so their absence cannot be shown by a run, only by their absence from the source. **Mixed-version behaviour, read from the source and not run:** the key survives in the stored NVS blob until the actions section is next written - `findField` has no entry for it, so it is skipped - and a stale web bundle that still posts it is refused up front by `validateRequest` (`"hkDumbSwitchMode" is not a valid configuration key`), not applied and not ignored. TinyS3 `app` builds and the host suite is unchanged at 291 checks / 0 failures |
| 40 | A battery change at the door: one request either reaches a terminal position or says why it cannot, no opposite `COMMAND` is written for one person's presses, and a board restart names its reason over the network | **measured 2026-12-05, owner-swap plus a witnessed second swap, and it fails on all three clauses.** Sequence, from `/tmp/eqiva/ws_battery_watch.log` (board log over `/ws`) and `/tmp/eqiva/both_directions.log`: cells out → `scan/peer-not-found` twice, `connect to 00:1a:22:18:44:e2 within 1500 ms failed: timeout`, 9 scan passes, with the worker still alive (`jobsRun` advancing) — so neither the `radio-unavailable` latch nor `connect could not start: no-memory` was involved at that point. Cells in, then presses from HomeKit and from HTTP. **What the lock answered:** every read of STATUS_INFO was `75:01:00:00` → position `Unknown`, for over 20 minutes; `STATUS_CHANGED (0x05)` appeared **twice** in the whole capture. **What the board did with it:** 8 `COMMAND`s written, 4 LOCK and 4 UNLOCK, each one logged `COMMAND … sent from UNKNOWN`, because `motion::alreadyAtTarget(cmd, Unknown)` is false; 33 sessions, of which 25 were plain reads (`close/ok`) and 5 ended `command/actuation-failed` or `command/timeout` after holding the single worker for `total=60,851–67,395 ms`. `Request #2: superseded`, and `#1`, `#3`, `#4` all `expired` at the 120 s deadline. That is the outage the owner saw: no press ever settles, and a reboot clears the queue and the request record, which is exactly why it "started working normally" afterwards. **Not established:** whether the bolt physically travelled at all — the owner was not at the door, and the inference that it did not rests on the two `STATUS_CHANGED` reports and the position still `Unknown` a quarter of hour later. **A comparison that rules two theories out:** the session at 08:21:15, just after the *first* swap, did move the bolt — `cmd=1 motion=1 action=12499 ms notify=100 raw=75:81:0B:00` → `Locked`. It polled *faster* (8 reads/s) than the failures (5.6/s), so read rate is not the cause, and `batteryLow` was set in the answer of the session that worked and clear in the ones that did not. What differs is the lock: after the second swap no command has moved it, in either direction, which points at the lock needing a manual turn to re-home — **not tested, and it is the first thing to test at the door.** **Separate fault found in the same capture: the board rebooted itself three times** (08:20:37, noticed by the owner; 09:02:16 and 09:06:21, inside the capture), each time mid-session while watching a commanded bolt, 3.7 s after its last log line, with no WARN or ERROR anywhere before it, and nothing over the network saying why. See the Memory table: the same boot's internal low water went 39,828 B → 13,620 B, and the next boot reached 1,068 B. **Diagnostics landed with this row** (compiled, not yet pushed to the board): `esp_reset_reason()` as a token on `/eqiva/status` (`resetReason`, `resetUnexpected`) and in the `sysinfo` frame (`reset_reason`, `reset_unexpected`) plus the boot log line, because the `/ws` backlog does not exist until the web server is up and cannot carry that line; `bleHostUp` (the latched `hostUp()` in `runner.cpp`, which nothing clears — `Runner::startHost()` runs once at `EqivaController.cpp:150`), `jobQueueBacklog` (`uxQueueMessagesWaiting`, depth 8, the one reason `enqueueReconcile` refuses a press) and `lastJobAgeMs` on `/eqiva/status`; a `position=` line for every STATUS_INFO instead of only the session's last one; and `heap=`/`low=` on the session summary line with an error below 8,192 B. `scripts/_eq3.sh` prints `host=`, `queue=`, `age=`, `boot=` and `reset=`. **Still open, and deliberately not changed by this row:** the policy — a bounded `Unknown` streak instead of a 60 s deadline-decided watch, real spacing between `STATUS_REQUEST`s, and never answering an in-flight `COMMAND` with the opposite one. PLAN 1U/2U stay open until the lock is re-homed and one clean request in each direction is seen |
| 41 | `COMMAND` goes out before anything is asked of the lock, so a press costs one link setup and not a link setup plus a status answer that may never arrive | The command is written as soon as the session is open; the session then watches for the position that command was meant to produce. Nothing may skip a write, `writesSkipped` stays at 0, and a command can reach a bolt already travelling | changed 2026-12-05 on the owner's instruction: at the door, press-to-motor had grown to several seconds. The wait is the pre-write read — `messageMs` is 6 s per attempt, twice, paid in full whenever the lock does not answer the question, and a session that gets no answer then fails into a re-decide 5 s later in a *fresh* connection. Bought back: that wait, ~0.1–0.3 s when the lock answers and 12 s plus a reconnect when it does not. Given up, stated rather than discovered later: a request for the position the bolt already holds now costs a real `COMMAND` and a possible redundant motion; the "do not fight a bolt mid-motion" guard is gone; `eqivaPolicy::Next::Reconcile` survives only for a session that never reached the write. Kept: the verdict comes only from the lock — `sendCommandAndWatch` still watches for the position the command was meant to produce, and only a report naming it settles a request `verified`, with `motion::observe` now called at `before = Unknown`, which leaves an unchanged bolt `never-moved` instead of proof. This supersedes the skip half of 6 and 38: `request-eq3.sh decide` now asserts exactly one `COMMAND` with `writesSkipped` flat, and stands behind `--bolt-ok` because it moves the bolt. Off-door: host suite **336 checks / 0 failures**, TinyS3 `app` builds (`0x1e44c0` B, 37 % free in its slot). **Not measured:** the one thing this change exists for — press-to-motor at the door, before and after |
| 42 | A board whose uplink stays down raises its own access point without anyone asking, and does not raise it for a blip that already recovered | Downtime, not a count of disconnect events; off for Ethernet installs; never a second portal in one boot; the entry runs on its own 8 KiB task, never on `hs_cmd` | **measured on the bench 2026-12-09 — classic ESP32 `c8:c9:a3:d1:c3:04`, uplink paused deliberately; host-checked before that.** `main/include/WifiLossRecovery.hpp::decide()` is checked by `testWifiLossRecovery` in `test/host/src/tests.cpp` — under-grace stays quiet, exactly-at-grace fires, a reconnect clears the clock, Ethernet and a portal already up stay quiet, and the unsigned subtraction keeps downtime correct across the 49.7-day `millis()` rollover. The entry path itself (watchdog tick in `loop()` → `request_setup_ap()` → the fork's own `start_setup_ap()`, which is the scan-picked channel, 15 dBm, HT20 bring-up from BENCH 18/19, not the guide's pinned channel 11 at full power) compiles for TinyS3 and **was unseen on a board until 2026-12-09**, when the whole sequence came off the console: the drop at `[138791][I][wifi] ap_probe_send over, reset wifi status to disassoc`, then `[258835][W][Main] Uplink down for 120 s - the uplink stayed down.` — 120.04 s of downtime, so the clock is downtime and not a count — then `Setup AP channel: choosing channel 6 (8 networks heard)`, the lease naming itself as resolver with all four numbers `ESP_OK`, `Setup access point HK_A3D1C306 at 192.168.4.1` 5.5 s after the ask, and `AP state (at start): mode=2` (the station is kept, still trying). Timestamped run below, under "Wi-Fi-loss recovery, ported 2026-12-09" |
| 43 | A portal the watchdog raised reboots the board back onto its stored credentials, and nothing else — not a portal a person opened, not a save, not an update, not a bolt mid-motion | Idle timer, re-armed by web activity and doubled while a client is associated; the only portal exit is `end_setup_ap()` → `esp_restart()`; a board with nothing stored holds the portal open instead of cycling | **measured on the bench 2026-12-09; host-checked before that.** `wifi_loss::decideExit()` is checked by the same suite: a portal that was *asked for* is held forever (this fork's deliberate deviation from the guide, because four such clocks closed live setup networks on 2026-12-03), save / OTA / momentary-output / bolt-in-motion each hold it, an associated client doubles the idle window, and no-stored-credentials holds rather than cycles. The reboot, the NVS marker and the lease fix are now **read off a console**: `[487577] Portal up for 223 s with no web activity (idle 120 s) - rebooting to retry stored credentials.` → `[487581] Ending the setup access point: the portal sat idle and the stored credentials are worth retrying` → `rst:0xc (SW_CPU_RESET)` at 489,600, which is `AP_TEARDOWN_FLUSH_MS` to the millisecond → next boot `[842][I][Boot] Reset reason: software (3)` plus `[845][W][Boot] The portal watchdog has rebooted this board since the link last came up.`, cleared at `[8121]`. No stack-floor warning appeared anywhere in a full portal entry, so `ipc0`'s margin through the DHCP stop/set/set/start dance held on the classic board, and `ap_off` ended with 1,120 B of its 4,096 B unused. **The repeat defect found in the first run, fixed:** the tick runs at 20 Hz and `decideExit()` is stateless, so every tick inside the 2 s teardown window answered `Reboot` — 37 WARN lines and 37 NVS `open`/`set`/`commit` cycles of the marker key, measured in the 2.018 s before `rst:0xc`. A one-shot (`s_portalRebootAsked`, cleared on any pass that stops pointing at a reboot and on a failed teardown schedule; `end_setup_ap()` now returns whether a teardown is in flight) makes it one line, which is what the run above shows. The latch is in `main.cpp`, out of reach of the host suite, so its proof is the line count, not a check count |
| 44 | The log stream is a build option, so the profile that cannot pay for it says so at configure time instead of at runtime | `CONFIG_EQIVA_SERVE_WS_ROUTE` (default **n**) replaces the `kServeWsRoute = false` constant; `/ws` and `/eqiva/logs` are registered only under it; the classic ESP32 and TinyS3 layers opt in, the ProS3 layer does not | configured and measured on the classic bench board 2026-12-09: with one attached client, internal low water 80,856 B → 77,708 B (**3.1 KB**), `ws_frames_dropped` 0, `ws_send_task` 1,096 B of its 4,096 B stack free; the option costs no flash (−64 B, the two skip branches deleted). Taken for the TinyS3 on purpose the same day, because without a `/ws` answer `ota-eq3.sh` prints `version unknown (no WebSocket answer)` and **skips** its version and boot-slot checks rather than failing them. Measured there, one client attached on purpose: `internalFree` 86,491 → 82,799 B (**3.7 KB**), `internalLowWater` 40,896 → 39,828 B (**1.1 KB**), and the `httpd` task's stack 4,444 → **1,308 B** free with the socket open — now the tightest per-task margin on that board. That is not check 40's **9.3 KB**, and both figures stand: check 40 measured a board already down to 16,072 B internal mid-session, so what it caught is the buffering behind a log burst, not the socket. `/ws` survived the classic board's outage: the client socket died with the route and the server logged `Removed WebSocket client fd=53, remaining: 0`, status timer included. Side effect found with a client attached: the 5 s status report prints `task IDLE0/IDLE1 has 912 B of stack left, under the 1024 B floor` — IDF's idle stack is 1,536 B and this tree's floor is 1,024 B, so the warning is true about a real margin and only the cadence is noise; `CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=2048` is now in `sdkconfig.defaults`, and on the TinyS3 that report now reads `IDLE0: 1,172 B`, above the floor |
| 45 | The config layers a build claims to read actually reach that build, and a claimed board capability is measured rather than asserted | `scripts/check-sdkconfig-layers.sh` compares each `build-*/`'s generated `sdkconfig.<target>` against the layer list its own `CMakeCache.txt` names (`SDKCONFIG_DEFAULTS`, which `eq3_build` does not set), separating drift from symbols the target does not have and from choice members a later layer overrides | found and fixed 2026-12-09: ESP-IDF loads layer files first and the generated `sdkconfig` on top, so an already-written value wins and a layer change reaches only new symbols — 15 of the TinyS3 layer's symbols were not in effect on the board in daily use, among them the Wi-Fi IRAM pair the Memory table credits with −30 KB of static D/IRAM, the coredump/panic-handler pair costed at 17,052 B, and `CONFIG_FREERTOS_USE_TRACE_FACILITY` (which is why that board's status line printed `worst=-`). Taking them measured **+32 KB internal free** on the door board (57,159 → 89,579 B at the first poll of a fresh boot). Choices need the sibling deleted, not just the wanted member unset — unsetting `…COREDUMP_ENABLE_TO_FLASH is not set` changed nothing while `…ENABLE_TO_NONE=y` stood. Same run settled an assumption in `sdkconfig.defaults.tinys3`: it claims the PSRAM "is on this board" while naming the package `ESP32-S3FN8`, a no-PSRAM part, and no TinyS3 had ever reported a PSRAM figure — measured now at `psramFree` 8,376,908 B, so the claim was right and the reason given for it was not |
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

**Check 41, that same evening, and `rc=15` is not a heap symptom.** Read from the vendored
NimBLE (`components/bt/host/nimble/nimble/nimble/host/src/ble_gap.c`), `ble_gap_disc_ext_validate`
has exactly one path that returns 15 — `BLE_HS_EBUSY`, returned when `ble_gap_conn_active()` is
true — so every `rc=15` in this project's logs, including the low-heap one in check 40, means a
**connection procedure was still in flight**, not that the allocator had failed. The bench console
of 21:42:45 shows the whole sequence, and the sequence is ours:

```
21:42:45 [E][NimBLE]  ble_gap_disc_ext_validate rc=15
21:42:45 [E][EqivaBle] scan could not start
21:42:45 [W][EqivaBle] 00:1a:22:18:44:56 not seen within 10000 ms over 0 scan passes
21:42:45 [I][EqivaBle] status ... -> scan/peer-not-found total=1517ms scan=13ms connect=0ms
```

`connectPeer()` cancels its direct connect with `ble_gap_conn_cancel()` and returns; that call is
a request, and the host clears its in-flight flag when the controller answers a few milliseconds
later. `run()` then calls `scanPeer()` immediately, GAP refuses, and the session reports
`scan/peer-not-found` for a lock that was never listened for — 13 ms and 0 passes of a 10 s
budget. That is the shape of "hit and miss" at the door, and it has nothing to do with signal:
that same session window carried RSSI −51…−59 dBm and 8 clean sessions out of 10.

Three changes, all on the board as of 22:07:53, and the reason a failed connect was invisible:

- GAP is now given up to 1 s to unwind after a cancelled connect before anything else is asked of
  it, and a scan that is refused is retried up to four times when the reason is one that clears by
  itself (`gap-busy`, `gap-already`, `preempted`, `try-again`). Refusal class, retry rule and the
  reporting decision live in `components/eqiva/include/eqiva/gap.hpp` and are host-checked (the
  suite is at 355 checks, 0 failures).
- A scan that never ran is reported as `scan/radio-unavailable`, never as `peer-not-found`. The
  page already renders that token, so nothing new is needed on the front end.
- The connect failure reason moved from `LOGD` to `LOGI`: at log level 3 it was not being printed
  at all, which is why the 9,698 ms session at 21:46:47 ended `connect/connect-failed` with no
  reason recorded anywhere. On the new build the same line appears:
  `connect to 00:1a:22:18:44:56 within 1500 ms failed: no response` (22:07:58, and that session
  then scanned, connected and ended `locked=1`).

What is **not** established: whether the refusal caused any of the door board's panics — it is a
session failure, not a memory event. What is established is that the log blamed the lock for our
own GAP race, and that the real absence case is now distinguishable: the honest full-budget
failure looks like `not seen within 10000 ms over 9 scan passes`, `scan=10169 ms`.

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
block, internal low water since boot, the internal total the allocator was
handed, PSRAM free and largest PSRAM block, the BLE worker's minimum free stack,
and `taskStacks` - every live task's minimum free stack, worst headroom first.
All values are bytes on ESP-IDF — including the stack, whose field used to be
called `workerStackFreeWords` and is now `workerStackFreeBytes`, because
`uxTaskGetStackHighWaterMark()` returns bytes there. A task that has already
deleted itself is not in that list, so the transient ones (`ota_task`,
`wifi_save_task`, `eth_save_task`, `ap_start`, `ap_off`, `ap_watch`, `hs_cmd`)
log their own mark with `task <name> ends with N B of its stack unused` when
they finish. A milestone is only closed if the low water does not fall between
runs and no task ends below 1 KiB free.

### The 2026-12-06 RAM change, and what it was measured against

Nothing here was measured on a board yet — the numbers are linker-map figures
from `idf.py size` on `build-ram-tinys3` against `build-tinys3`, both from this
tree. The board rows are what close it.

One table, both sides of the trade, from `idf.py size` on the two maps (`esp_idf_size`, IDF v5.5.5, target esp32s3). The RAM did not appear out of nothing: it is code that stopped being copied into D/IRAM at load time and now executes from flash.

| Build | Static D/IRAM | Used Flash (`.text` + `.rodata`) | app .bin |
| --- | --- | --- | --- |
| baseline: `sdkconfig.defaults` + `.tinys3`, `build-tinys3` | 173,659 B of 341,760 (50.8 %) | 1,829,913 B (1,524,048 + 305,312) | 1,983,680 B |
| the switches below + the diagnostics + the two web-asset routes, coredump **off** | 144,787 B (42.4 %) — 28,872 B back to the heap | 1,865,553 B (1,559,112 + 305,888) | 1,990,400 B |
| same, with `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y` and the panic handler in IRAM | 161,839 B (47.4 %) — only 11,820 B back | 1,865,533 B (1,559,004 + 305,976) | 2,004,720 B |
| **as shipped:** same, coredump on with `CONFIG_ESP_PANIC_HANDLER_IRAM=n` | **143,591 B (42.0 %)** — 30,068 B back to the heap | 1,885,097 B | 2,005,008 B |
| **as shipped now:** same, at IDF's 32 KB data cache (the 16 KB cache line removed, see below) | **143,543 B (42.0 %)** — 30,116 B back to the heap | 1,885,061 B | 2,005,952 B |

So the price of the RAM change is ~35,600 B of flash sections, net +21,000 B in the image: the same functions, relocated from `dram0_0_seg` to `.flash.text` and into the panic path. That is affordable in `with_ota_8mb.csv`'s 3,145,728 B slot (36 % free after this change) and fatal in `with_ota.csv`'s 1,966,080 B slot, which the esp32 target was already over.

The fourth row is the one that matters, and it was not obvious: coredump-to-flash costs **17,052 B of internal heap** unless the panic handler is also moved to flash. `components/espcoredump/linker.lf` says that with `ESP_PANIC_HANDLER_IRAM=y` (which `sdkconfig.defaults:107` sets, against IDF's default of `n`) every `core_dump_*` object is `noflash` and `esp_flash_api`/`esp_flash_spi_init` are pulled out of flash text as well. Turning that one switch off pays for the whole feature and leaves 1,196 B more than never enabling it at all. IDF's own caveat for the option: if the flash cache is disabled when the crash happens, the handler runs from flash after re-enabling it - a small added risk if cache state itself is corrupted, which is a plausible shape for a failure at a 1,068-byte heap low water.

A trap worth writing down, because it wasted a build: `sdkconfig.defaults*` is only consulted when the target `sdkconfig` file is **created**. An existing `sdkconfig.ram-tinys3` keeps whatever it already decided, so a line added to `.tinys3` afterwards is silently ignored - the first `build-ram-tinys3` with the coredump line in it still had `CONFIG_ESP_COREDUMP_ENABLE_TO_NONE=y`. Delete the generated `sdkconfig.<name>` (they are gitignored) or use a new `-DSDKCONFIG=` name after changing a defaults layer. A CI checkout is clean, so CI always gets the new values.

- `ESP_WIFI_IRAM_OPT=n`, `ESP_WIFI_RX_IRAM_OPT=n`: 18 KB of `libpp`/`libnet80211`
  stops being placed in D/IRAM. Price: Wi-Fi ISR latency, i.e. throughput.
- `FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y`: 9,879 B of `libfreertos`.
- `LIBC_LOCKS_PLACE_IN_IRAM=n`: 719 B. `LIBC_MISC_IN_IRAM` stays on because
  something selects it; the probe that asked for it off was ignored.
- `ESP32S3_DATA_CACHE_16KB=y`: **tried, measured to buy nothing, removed the same
  day.** The claim written earlier - that `components/heap/port/esp32s3/memory_layout.c`
  adds a 16 KB DRAM region at `0x3c000000` to the heap under a 16 KB data cache, so
  +16,384 B - was wrong. Same source, same toolchain, one option different
  (`build-c32-pros3`, a last defaults layer selecting `ESP32S3_DATA_CACHE_32KB`):
  `heap_init` regions are byte-identical at 16 KB and at 32 KB
  (`3FCAB180/0x3E590`, `3FCE9710/0x5724`, `3FCF0000/0x8000`), `0x3c000000` appears in
  neither, and static D/IRAM moves 48 B (143,591 → **143,543**), not 16 KB. The 32 KB
  region at `0x3fcf0000` is present under both cache sizes, so it is not this switch's
  doing. It is also set in the *bootloader*, so a board flashed with a 32 KB-cache
  bootloader and updated over the air with a 16 KB-cache app is a mismatch an app push
  cannot fix. Left at IDF's 32 KB default.

### Measured on the ProS3, 2026-12-06

The first board numbers. `ESP32-S3`, MAC `60:55:f9:f5:56:a8`, 16 MB Winbond W25Q128
(`Manufacturer: ef Device: 4018`), 8 MB quad PSRAM, flashed full-erase then the whole
image set (`bootloader` 18,384 B `@0x0`, table 3,072 B `@0x8000`, otadata 8,192 B
`@0x19000`, app 2,006,016 B `@0x20000`, `spiffs.bin` 1,048,576 B `@0x820000`), every
write hash-verified. Transcript: `/tmp/eqiva/pros3_boot_full.log`.

```
heap_init: At 3FCAB180 len 0003E590 (249 KiB): RAM      <- this build
heap_init: At 3FCE9710 len 00005724 (21 KiB): RAM
heap_init: At 3FCF0000 len 00008000 (32 KiB): DRAM
heap_init: At 600FE000 len 00001FE8 (7 KiB): RTCRAM

heap_init: At 3FCB26C8 len 00037048 (220 KiB): RAM      <- earlier build, same board
heap_init: At 3FCE9710 len 00005724 (21 KiB): RAM
heap_init: At 3FCF0000 len 00008000 (32 KiB): DRAM
heap_init: At 600FE000 len 00001FE8 (7 KiB): RTCRAM
```

The main heap region starts 30,472 B lower and is **30,024 B larger** (0x3E590 vs
0x37048), against the predicted static D/IRAM reduction of 30,068 B - the RAM change set
is real on hardware, to within 44 B of alignment. Caveat that keeps the number honest:
the two logs are not the same source tree, so a few hundred bytes of that belong to
`MemReport.cpp` and the new routes, and the cache-size difference between them
(32 KB then, 16 KB now) contributed nothing measurable - the `0x3fcf0000` region is in
both.

Everything else the boot answers:

- `esp_core_dump_flash: Found partition 'coredump' @ 920000 262144 bytes` - the partition
  added to `with_ota_16mb.csv` is on the board and the app finds it. An over-the-air app
  update could never have produced this line.
- `esp_psram: Found 8MB PSRAM device`, `Speed: 80MHz`, `SPI SRAM memory test OK`,
  `Adding pool of 8192K of PSRAM`, `Reserving pool of 32K of internal memory for
  DMA/internal allocations` - quad, not octal, as the bring-up note requires.
- `Wi-Fi transmit power limit applied: 60 quarter-dBm` - the cap is now in the ProS3 layer
  too, and the board applies it.
- `Setup AP channel: choosing channel 6 (9 networks heard)`, `Setup access point
  HK_F9F556AA at 192.168.4.1` - expected, because the chip erase took NVS with it: the
  board is unprovisioned, no Wi-Fi address, so `internalFree`/`psramFree`/`taskStacks`
  from `/eqiva/status` and the per-file web push are still blocked on a re-provision.
- `HTTP server started, free heap: 8465643` - PSRAM in the pool; internal numbers need the
  status endpoint.

### Same-source config A/B on the board, 2026-12-06

Both sides built from one tree with one toolchain and each flashed to the same ProS3:
branch layers (`build-pros3`) versus HEAD's layers (`build-oldcfg-pros3`,
`/tmp/head.defaults` + `/tmp/head-s3.defaults`). Script `/tmp/stack-ab.sh`, logs
`/tmp/eqiva/ab-{newcfg,oldcfg}-boot.log`. No third file differs, so this - not the
220 KiB row above, which came from a different source tree - is the number of record.

| | static D/IRAM | main heap region at boot (`heap_init`) | Used Flash sections | app `.bin` |
| --- | --- | --- | --- | --- |
| HEAD config | 173,659 B (50.8 %) | `3FCB2758` len 0x36FB8 = 225,208 B | 1,834,585 B | 1,988,352 B |
| this branch | **143,543 B (42.0 %)** | `3FCAB180` len 0x3E590 = **255,376 B** | 1,885,161 B | 2,006,048 B |
| difference | **-30,116 B** | **+30,168 B** | +50,576 B | +17,696 B |

The internal heap the board actually got moved by 30,168 B against a predicted 30,116 B -
the RAM change set is confirmed on hardware, to within 52 B of alignment. The cost is
50,576 B of flash sections and 17,696 B of image, and the image still has 2,188,352 B
(52 %) free in its 4 MB slot.

### The stack margin this exposed, and what it really was

`components/dns_server` (the vendored IDF captive-portal example) creates its task with
`xTaskCreatePinnedToCore(..., 4096, ...)`. Under the branch config that task **panicked the
board every boot while unprovisioned** - `A stack overflow in task dns_server has been
detected`, reached via the coredump in flash (`idf.py coredump-info`, `Crashed task ...
name: 'dns_server'`). Seven older captures of this board starting the same server show no
overflow, all on pre-change configs, so the change set is the trigger. The measurement
shows it is not the cause:

| build | stack still unused after socket setup | used |
| --- | --- | --- |
| branch config, 8,192 B stack | 4,172 B | 4,020 B |
| HEAD config, 8,192 B stack | 4,272 B | 3,920 B |
| branch config, same image, second boot | 4,336 B | 3,856 B |

Setup alone consumes 3,856-4,020 B of the example's 4,096 B - a margin of 76-240 B before
a single DNS query is answered - and the difference between the two configs is 100 B,
smaller than the 164 B spread between two boots of the same image. So the example's stack
was already the wrong size for this build; the change set only removed the last hundred
bytes of slack. Fixed by sizing the task at 8,192 B with its high-water mark logged, which
is the honest fix; it also means every other small stack in this tree is worth auditing on
its own terms, not because the change set eats kilobytes: `ws_send_task` 4,096, `hs_cmd`
4,096 (which has overflowed before, `/tmp/eqiva/serial_fix.log`), `initiator_task` 3,580,
`hw_event_task` 3,580. The mechanism question - whether Wi-Fi out of IRAM or
`SPIRAM_TRY_ALLOCATE_WIFI_LWIP` (which also makes the Wi-Fi TX buffers static) costs the
sending task stack - is answered "not measurably, at 100 B, for this path".

- `SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`, `MBEDTLS_EXTERNAL_MEM_ALLOC=y`,
  `BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y`: the Wi-Fi driver's, LwIP's, mbedTLS's
  and NimBLE host's allocations go to the 8 MB PSRAM. No map effect at all - this
  is 100 % dynamic, so the only proof is `internalFree`/`psramFree` here. It also
  forces the Wi-Fi TX buffers from dynamic to static allocation
  (`esp_wifi/Kconfig`: dynamic `depends on !(SPIRAM_TRY_ALLOCATE_WIFI_LWIP && ...)`),
  16 × ~1.6 KB allocated once at `esp_wifi_init()`.
- Worker stack 16,384 → **12,288 B**, from the rows above: the deepest path
  measured 4,908 B used (11,476 B free of 16,384), so 12,288 leaves 7.4 KiB
  untouched, 2.5x the measured peak. Task stacks cannot move to PSRAM
  (`portFREERTOS_HEAP_CAPS = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`,
  `components/freertos/heap_idf.c:43`), so shrinking is the only lever there.
- `FREERTOS_USE_TRACE_FACILITY=y` + `main/MemReport.cpp`: the cost of the above
  being measurable, +2,228 B of flash, ~20 B per task control block.
- `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y` **with `CONFIG_ESP_PANIC_HANDLER_IRAM=n`**:
  what it buys is a readable ELF image after the next `resetReason=panic` at a
  1,068-byte low water (BENCH checks 33/35/40), read on the host with
  `idf.py coredump-info` rather than a register dump over a serial cable. Enabled the
  obvious way it costs 17,052 B of the heap the crash is happening in; with the panic
  handler placed in flash it costs 1,196 B *less* than leaving it off. Only the
  `CONFIG_ESP_PANIC_HANDLER_IRAM=n` line in `sdkconfig.defaults.esp32s3` makes the
  feature affordable (it lived in `sdkconfig.defaults.tinys3` until the S3 layers
  were merged on 2026-12-10, see docs/eqiva/PROFILES.md), so the two lines ship
  together or not at all.

Measured and rejected, so nobody re-tries them: turning off Arduino modules
(`ARDUINO_SELECTIVE_SimpleBLE`, `ESP_Video`) bought **0 bytes**;
`ESP_WIFI_ENTERPRISE_SUPPORT=n` bought 781 B; `ESP_WIFI_AMPDU_*` off and the LwIP
socket/TCP-window trims were dropped from this change because the first is a
throughput feature and the second buys ~480 B statically while `TRY_ALLOCATE_WIFI_LWIP`
already sends the LwIP heap to PSRAM; `SPI_MASTER_IN_IRAM=n` buys 295 B and was
left on. Feature switches in this image are free in general, because
`--gc-sections` already discarded anything unreferenced — the flash that costs
something is the flash that is called.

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

## Sizes, classic ESP32 target, 2026-12-06

Reference build for everything below: `build-esp32-base`, `IDF_TARGET=esp32`,
defaults layers `sdkconfig.defaults;sdkconfig.defaults.esp32`, `sdkconfig`
regenerated from those layers. App `.bin` 2,014,112 B, total image 2,014,008 B,
static DRAM 66,328 B, static IRAM 102,927 B. The RAM switch set is present in it
(`# CONFIG_ESP_WIFI_IRAM_OPT is not set`, `# CONFIG_ESP_WIFI_RX_IRAM_OPT is not
set`, `# CONFIG_LIBC_LOCKS_PLACE_IN_IRAM is not set`,
`CONFIG_FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y`), so the 2026-12-06 RAM work is
in force in these numbers. It is 4,416 B larger than the 2,009,584 B image quoted
in the A/B tables above: that build's `sdkconfig` had been edited by hand and the
difference was not reproduced from the committed layers. The A/B deltas there are
same-source, so they stand; the layers are the reference from here on.

### What each block costs

`esp_idf_size --archives`, 95 archives, grouped. "image" = bytes that end up in
the app `.bin` (flash code, flash rodata, the flash copy of `.data` and of IRAM
code); IRAM/DRAM = internal RAM held at runtime. The rows sum to 1,996,670 B; the
other 17,338 B of the image is segment padding and linker glue.

| block | image | IRAM | DRAM |
|---|---:|---:|---:|
| Wi-Fi radio (net80211, pp, phy, wpa, coex) | 350,152 | 15,056 | 19,386 |
| compiled-in strings — one merged pool of every log/format/HTML literal | 183,114 | 1,251 | 56 |
| application (`main/`: managers, web server, HomeKit glue) | 179,814 | 26 | 3,914 |
| libstdc++ (locale + iostream) | 143,874 | 0 | 4,577 |
| Bluetooth + NimBLE host | 134,429 | 24,733 | 8,556 |
| TLS (mbedTLS, esp-tls, tcp/https transport) | 130,813 | 0 | 437 |
| C library (libc, libm, libgcc, newlib) | 111,639 | 685 | 1,544 |
| LwIP + esp_netif | 107,798 | 0 | 4,518 |
| system / boot / NVS / partition / RTOS / soc glue | 106,486 | 40,303 | 5,839 |
| libsodium (HomeKey crypto) | 74,271 | 0 | 67 |
| Arduino layer (WString, wiring, WiFi/Udp shims) | 73,594 | 0 | 4,118 |
| peripheral drivers (spi_flash, spi, gpio, i2c, uart, ledc, timer, rmt) | 62,835 | 13,884 | 2,073 |
| HTTP server + parser + mdns + dns_server | 56,889 | 0 | 2,067 |
| HomeSpan (HomeKit) | 55,769 | 106 | 3,771 |
| NFC reader stack (pn7160, pn532, DigitalDoorKey) | 51,429 | 56 | 8 |
| FreeRTOS + VFS + littlefs | 48,447 | 4,806 | 4,572 |
| Ethernet (esp_eth + LAN867x, incl. W5500/DM9051/KSZ8851SNL) | 47,733 | 126 | 12 |
| fmt | 28,392 | 0 | 0 |
| MQTT + JSON + CBOR + msgpack | 22,449 | 0 | 20 |
| eqiva BLE lock driver | 11,050 | 0 | 13 |
| misc (keyboard_button, LAN86xx PHY, network_provisioning) | 7,936 | 94 | 9 |
| loggable (log plumbing) | 5,954 | 0 | 70 |
| Wi-Fi extras (ESP-NOW, smartconfig) | 1,803 | 0 | 275 |
| **total** | **1,996,670** | **101,126** | **65,902** |

### The one refactor that mattered: HapOut off `std::ostream`/`std::streambuf`

HomeSpan's global output object `hapOut` is where every HomeKit reply is written:
the accessory/characteristic JSON, the pairing TLV8 exchange, the event pushes.
It buffered into a `std::streambuf` and presented itself as a `std::ostream`. The
streambuf vtable references `std::locale`, and that one reference drags in every
facet libstdc++ has. From `esp_idf_size --archive_details libstdc++.a`, allocated
bytes by keyword in that archive: money 31,456, istream 24,931, num_get 18,235,
facet 14,205, locale 7,988, num_put 6,185, ctype 4,658, numpunct 4,115, collate
3,125, codecvt 3,055, timepunct 2,922, messages 1,086 — for a device that formats
integers and JSON text.

`HapOut` now owns its 1024-byte put buffer (`putBase`/`putPtr`/`putLast` are
`pbase()`/`pptr()`/`epptr()`), keeps the existing `flushBuffer()` and `sync()`
bodies unchanged, and gets `write()`/`put()`/`flush()` plus `operator<<` for
`const char *`, `std::string`, integers, enums, `char` and `bool` (decimal by
hand, no `num_put`). `TLV8::osprint` became a template so it takes whatever it is
handed, as it always effectively was.

| target | app `.bin` before | app `.bin` after | delta | static D/IRAM before | after |
|---|---:|---:|---:|---:|---:|
| `esp32` (PICO-D4 bench board) | 2,014,112 | **1,853,936** | **−160,176** | 66,328 DRAM | 61,736 (**−4,592**) |
| `esp32s3` (ProS3 config) | 2,006,048 | **1,845,024** | **−161,024** | 143,543 D/IRAM | 138,943 (**−4,600**) |

Measured, both from `esp_idf_size` on the two maps of the same tree.

Those bytes become the *encrypted* HAP payload, so the equivalence claim is
tested, not asserted: `test/host/src/hapbuf_equiv.cpp` (registered as a ctest)
puts upstream's streambuf buffer and this one side by side and compares the
chunks each hands to the hash on the same input — writes of 0, 1, 5, 1022, 1023,
1024, 1025, 2047, 2048, 4096 and 9999 bytes with single characters interleaved at
the 1023/1024 boundary: 73 chunks, **identical** — and compares integer formatting
against `std::ostream` on 15 values including `INT_MIN` and `UINT32_MAX`:
**identical**. It transcribes both designs rather than compiling the firmware's,
which is the limit of what it proves. The real gate is a paired iPhone on the
bench board, still to run.

### Withdrawn and dead ends, with numbers

- **Exception tables are not in the image.** The map carries `.xt.prop` 147,816 B
  and `.xt.lit` 2,968 B, and an earlier note treated them as 7.4 % of the image.
  Wrong: `xtensa-esp32-elf-readelf -S` shows both with no flags, address 0, at
  file offset 0x23e5673 — past the end of the 2,014,112-byte `.bin`. 0 B of
  flash, 0 B of RAM. Two probes agree: `-fno-unwind-tables
  -fno-asynchronous-unwind-tables` reached 1,684 compile commands via
  `idf_build_set_property` and left `.xt.prop` at 147,816 B and the `.bin` at the
  same size; the same flags through `CMAKE_C_FLAGS` were ignored by the toolchain
  and cost +4,416 B. The CMakeLists change was reverted.
- **"90,094 B for the locale cut" was wrong.** Measured in three steps: keeping
  the `ostream` base and only shadowing `operator<<` gave **+112 B** (nothing);
  removing `ostream` alone gave **−4,480 B**; removing the `streambuf` base gave
  the **−160,176 B** above.
- **Logging is already minimal.** `CONFIG_LOG_MAXIMUM_EQUALS_DEFAULT=y` at INFO, so
  debug/verbose call sites are compiled out. A probe with `LOG_DEFAULT_LEVEL=WARN`
  plus `LOG_MAXIMUM_LEVEL=INFO` moved the image by +16 B. The 183,114 B string
  pool is live INFO/WARN/ERROR text and the setup-portal HTML: it shrinks only by
  deleting text.
- **SPI Ethernet MAC drivers cannot be cut by config.** `ETH_USE_SPI_ETHERNET=n`
  breaks the Arduino `Ethernet` library (`spi_host_t` undeclared in its `ETH.h`);
  turning off only DM9051/W5500/KSZ8851SNL breaks our own
  `main/include/eth_structs.hpp`, which lists W5500 boards in its preset table.
  Both probe builds failed to compile; nothing measured.

### Partition layout for 4 MB boards

`with_ota.csv` pairs two 0x1E0000 app slots with a 0x20000 littlefs, and that
filesystem cannot hold the web bundle: packing 165,901 B of `data/dist` fails with
`LittleFSError -28: LFS_ERR_NOSPC` at the `littlefs_spiffs_bin` step, so the
classic target could not produce a flashable image set at all. `with_ota_4mb.csv`
(selected by `sdkconfig.defaults.esp32`, never globally) is nvs 0x10000 + otadata
0x2000 + app0/app1 0x1D0000 (1,900,544) + spiffs 0x40000 (262,144) = 0x400000
exactly. Verified: `spiffs.bin` now packs at 262,144 B, and the HapOut cut puts
the app at 1,853,936 B in that slot — 46,608 B spare. This layout is not
OTA-compatible with `with_ota.csv`: offsets differ, such boards are reflashed.

### The classic ESP32 bench board, first boot

`ESP32-PICO-D4` (dual-core 240 MHz, 4 MB embedded flash `c8/4016`, 40 MHz crystal,
MAC `30:83:98:c6:18:64`, USB bridge enumerates as `/dev/cu.wchusbserial20320`),
flashed with `with_ota_4mb.csv` after a full chip erase. Everything below is this
board's own log or its own `/eqiva/status` answer, with the HapOut cut in the
image.

| state | `HTTP server started, free heap` | internal free | largest block | low water |
|---|---:|---:|---:|---:|
| setup AP up (AP+STA, captive portal) | 23,540 | 55,888 | 26,624 | 29,088 |
| setup AP gone, STA only, after reboot | 39,064 | 59,888 | 31,744 | 54,600 |

`internalTotal` 275,392 B, `psramFree` 0, `workerStackFreeBytes` 8,780. The setup
access point therefore costs about 15.5 KB of the ~60 KB of internal heap this
target has — which is the context for the one real fault this board found:

The captive-portal run went all the way to the hand-off (`station: … join`,
`connected with Skynet-Machines`, MISCDATA saved, `Finish requested: … handoff=1
station=1`) and then the board did not leave the AP:

```
[Main] Ending the setup access point: the browser reached the Wi-Fi setup landing page
[Main] Could not schedule the setup access point teardown
```

That line is `xTaskCreate(ap_off_task, "ap_off", 8192, ...)` returning
`errCOULD_NOT_ALLOCATE_REQUIRED_MEMORY`: the teardown task could not get **8,192 B
of contiguous internal RAM** at the moment the heap is at its smallest, so the AP
stayed up and the portal sat on "restarting on your network". Re-requesting
`POST /setup/finish` from the LAN address a minute later did succeed
(`Captive-portal DNS server stopped`, `Setup access point is off (mode 3 -> 1)`,
`task ap_off ends with 5196 B of its stack unused`, then `Restarting`), so the
size — not the logic — is what failed; the heap at the failing moment was not
logged, so that part is inferred and the failure line now prints
`internal heap %lu B free, largest block %lu B` to make it a measurement.

`ap_off` used 2,996 B of its 8,192 B, so its stack is now 6,144 B: over 3 KB of
margin and 2 KB less asked of the heap exactly where it is tightest. For the same
record on this target, `dns_server` reported 4,308 B unused of its 8,192 B, i.e.
3,884 B used.

### The hand-over that died without saying anything, same board, 2026-12-06 later

With the 6,144 B teardown task in the image, a second portal run reached the hand-off
and then the board went mute. Console over `/dev/cu.wchusbserial20320`; wall times from
the capture host, millisecond figures from the board's own clock:

```
16:35:07 [120014] [esp_netif_handlers] sta ip: 10.9.30.90, mask: 255.255.255.0, gw: 10.9.30.1
16:35:08 [120909] [ConfigManager] 'MISCDATA' successfully saved and updated.
16:35:11 [123931] [WebServerManager] Finish requested: host='192.168.4.1' lan=10.9.30.90 ap=192.168.4.1 mode=3 apClients=1 handoff=1 station=1
16:35:11 [123941] [Main] Ending the setup access point: the browser reached the Wi-Fi setup landing page
16:35:13 [125939] [example_dns_redirect_server] dns_server stack: 4352 B of its stack still unused   <- last line ever
```

`Ending the setup access point` at 123,941 ms means the task **was** created — there is
no `Could not schedule` line, so this is not the fault above — and it sleeps 2,000 ms to
let the response flush, so it woke at 125,941 ms, **2 ms after that last line**. What
followed was 4 min 28 s of nothing at all: not the `Captive-portal DNS server stopped`
line the task prints as its first act, not `Setup access point is off`, not a panic, not
a backtrace, not a boot banner. Meanwhile the access point went on beaconing — the phone
stayed attached to `HK_98C61866` — and the web server answered with an empty body. From
the phone that is indistinguishable from the fault above: the portal sits at "restarting
on your network" and the self AP never goes away.

The first call the task made was `stop_dns_server()`, which in this component is
(`components/dns_server/dns_server.c:304`):

```c
handle->started = false;
vTaskDelete(handle->task);
free(handle);
```

That deletes a task which at that instant was blocked in `recvfrom` on the
captive-portal socket, and frees the handle that task dereferences in its loop. **Which
lock it wedged is inferred, not shown**: a hang that kills the log leaves no verdict
behind. Measured is that the silence begins at that call, at a distance of 2 ms.

A second, independent way for the same line of work to fail on this board, measured at
16:47:13 of an otherwise idle board with the fix below already in the image:

```
16:47:13 [W][WebServerManager] task ipc0 has 312 B of stack left, under the 1024 B floor: the next deeper call path corrupts memory rather than failing
```

`ipc0` is the task `WiFi.softAPdisconnect()` and `WiFi.mode()` do their work on — the two
calls the teardown made — and here it carries 312 B of margin.

**The change.** `ap_off_task` now waits for the response to flush, prints one line
saying where the board will be, prints its own stack mark, and calls `esp_restart()`. It
stops no task, frees no socket and touches no Wi-Fi mode: the restart ends the access
point, the redirect server, the socket and the task itself in one instruction, on a board
that had 11-26 KB of internal heap free at the moment the old version wanted several KB
of it. Its stack drops to 4,096 B, because what is left of the work is a log line and a
restart; the mark the task now prints before restarting is what will say whether 4,096 is
right. That the next boot stays station-only rests on two things that were true in the
run above: the credentials are written before the restart (`'MISCDATA' successfully
saved`, 16:35:08), and `start_setup_ap()` is reached only while the station is down.

**Also recorded, same change, unrelated to this fault:** `NFC_READER_TYPE` now defaults
to `3` (none) rather than `0` (PN532), because that is what every board of this fork
that has been looked at ends up set to anyway. Measured cost of the old default on a
board that has never been configured: 184 lines of `Error establishing PN532 connection
(err=2)` x2, `Reader initialization failed.`, `Reconnect attempt failed. Retrying in 5
seconds...` inside one 11-minute console capture — four lines every five seconds,
forever, on every boot. That is what the console looks like when it is the instrument
rather than the socket, and it buries the lines that matter.

**Measured at the board, 2026-12-06 18:21, same board, after the change** — the hand-over completed, which is the whole point of the change:

```
18:21:29 [93501] Finish requested: host='192.168.4.1' lan=10.9.30.90 … handoff=1 station=1
18:21:29 [93519] Ending the setup access point: the browser reached the Wi-Fi setup landing page
18:21:31 [95527] Restarting; the board will be at 10.9.30.90              <- 2,008 ms later
18:21:31 [95529] task ap_off ends with 1120 B of its stack unused         <- of its new 4,096 B
18:21:39 [ 7162] connected with Skynet-Machines, aid = 22, channel 11     <- boot banner: it rebooted
18:21:40 [ 8263] sta ip: 10.9.30.90
18:21:40 [ 8319] LittleFS mounted: 184320/262144 bytes
18:21:40 [ 8339] HTTP server started, free heap: 48,320
```

No `Setup access point HK_98C61866 at 192.168.4.1` line appears after the reboot, so the
access point is gone and stays gone; and the two lines that used to be followed by 4½
minutes of nothing (`Ending …` then the DNS task's own stack mark) are now followed 2 s
later by the restart, exactly as designed. `ap_off` itself used **2,976 B of the 4,096 B
it was created with** — 1,120 B of margin, which is 96 B above the fork's own 1,024 B
warning floor, so the size is right but not generous.

**A different fault, still open, seen in the same run.** Immediately after the reboot,
requests from the phone fail server-side on the LAN interface too, not just on the
access point: `httpd_sock_err: error in send : 11` at 18:22:01 and again at 18:22:07,
then `error in send : 104` (reset) and `: 128` (host unreachable), and
`httpd_uri: uri handler execution failed` — the page never arrives, which is the blank
page reported from the phone. The same shape appeared earlier from the access point side
at 18:20:25–18:20:36. The server is not short of memory (`free heap: 48,320`) and the same
asset served to a desktop client over the LAN is fine: `GET /assets/vendor-B_jk2DRW.js`
(Accept-Encoding: gzip) answered `200`, **83,472 B**, in 0.55 s / 0.40 s / 0.58 s on three
tries. So the send path breaks with the phone as the client, mid-response, and
`handleStaticFiles` turns any send error into `500 … "TLS send error"` and abandons the
rest of the file (WebServerManager.cpp:772-786, a 4 KB chunk loop with
`vTaskDelay(5 ms)` after every chunk on the one httpd task). What closed the client's
window, and whether the errno 11 is a stalled phone or the hand-over killing a request in
flight, is **not established**.

**One confirmed robustness gap in the same handler:** the bundle in LittleFS is stored
gzipped (`/assets/x.js.gz`), and the `.gz` variant is only chosen when the request
advertises `gzip` in `Accept-Encoding`. A client that does not gets `200` for the 334-byte
`index.html.gz` and `404` for all five assets — verified with `curl` without
`Accept-Encoding` — i.e. a blank page. Browsers do advertise gzip, so this is a gap
rather than the phone's fault, but it is what the page looks like when it is hit.

**Correction to that correction, same evening, after the owner retested.** The blank page is not
retired: on a fresh portal run, the **first** load after joining the access point failed the same
way and the second attempt (cancel, rejoin) worked. Console, 19:27:

```
19:27:05 [64534][W][httpd_txrx] httpd_sock_err: error in send : 11
19:27:05 [64542][W][httpd_resp_send_err] 500 Internal Server Error - TLS send error
19:27:11 [70534][W][httpd_txrx] httpd_sock_err: error in send : 11
19:27:11 [70536][W][httpd_uri] uri handler execution failed
19:27:23 [82805][W][httpd_txrx] httpd_sock_err: error in recv : 104   (×2)
```

So the pattern is: **the first portal load after the join dies, a retry succeeds.** That is the
reproducible form of the complaint, and it is what the owner has been reporting all day. It
survives `max_open_sockets = 8` and `/ws` detached.

### Experiment on the bench board, 2026-12-06 evening: two web-server knobs, changed to be tested

Upstream at the fork point has the same streaming handler (`4 KB` chunk loop, `vTaskDelay(5 ms)`
per chunk, `500 "TLS send error"` on any send error), the same `max_open_sockets = 4`, the same
`lru_purge_enable = true`, the same `CONFIG_HTTPD_WS_SUPPORT=y` and the same UI code that opens
`/ws` — verified with `git show 1bc425f:...` rather than by reading the current file. So the load
failure is not a fork edit of the web path. What the fork changes around it is the machine:
NimBLE central on, `CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y`, `CONFIG_LOG_DEFAULT_LEVEL` WARN → INFO
(every log line becomes a WebSocket frame to every attached client), plus 19,859 B of flash for
`eqiva` and `eqiva_ble`.

Two knobs were changed on the bench board, to be settled by the retest and not by argument:

1. `max_open_sockets` 4 → **8**. Rationale: the SPA connects `/ws` on every page load and keeps it
   for the whole visit (`data/src/routes/layout.svelte` → `ws.connect()`), so one of the four
   sockets is occupied by the log stream while a browser asks for five assets at once, and with
   `lru_purge_enable = true` the fifth connection closes the least-recently-used session
   mid-response. Cost: a slot is a permit, not an allocation; a live connection carries its lwIP
   PCB and its 5,760 B send buffer, against 48,320 B free at `HTTP server started` on this target
   (25,340 B measured with the setup access point up).
2. `/ws` **not registered on either route table**, behind `kServeWsRoute = false` in
   `WebServerManager.cpp`, so no browser holds a socket and no log frames are pushed on the one
   httpd task that streams the page assets. The live log page, the OTA progress frames and the
   pushed notifications stop working; the serial console carries the same log.

**Outcome of the retest: neither knob changed the failure** — first portal load still produced the
`error in send : 11` → `500` pair at 19:27:05, on a build where the log stream cannot be reached
and eight sockets are permitted. Both are left as they are (they remove load and remove a socket
hog), but neither is the cause.

### `/ws` is a build option now, and the classic bench target takes it — 2026-12-09

`kServeWsRoute` was a `constexpr bool`, so putting the log stream back meant editing source. It is
now `CONFIG_EQIVA_SERVE_WS_ROUTE` (`main/Kconfig.projbuild`, default n) and the classic target
opts in through `sdkconfig.defaults.esp32`. That keeps the door targets on the profile they were
measured with, which is the point: the only board here that runs BLE central stays without the
route.

**Superseded 2026-12-10:** all three profiles now take the route, and the sentence above about
the door targets staying on the profile they were measured with is the reason this needs a
correction rather than a footnote — that claim was holding up a divergence that had already
gone stale on its own. The ProS3 profile's config file predated three stack sizes the top layer
measures (`ipc` 1,280 B where the layer says 3,072 B, `nimble_host` 4,096 B where it says
5,120 B, `idle` 1,536 B where it says 2,048 B), so nothing about that profile was still as
measured. With the route on there too, `scripts/ota-eq3.sh` can verify a push to the ProS3 over
the network instead of printing `version unknown (no WebSocket answer)` and skipping its own
version and boot-slot checks. Cost as measured (check 44): no flash, 3.1-3.7 KB of internal heap
per attached client, only while one is attached. See docs/eqiva/PROFILES.md.

What comes back where the option is taken: the log page in the UI, `scripts/eq3_wslog.mjs` (the
console without a cable, which check 40's crash hunt ran on), the OTA progress frames, the pushed
notifications, and `scripts/ota-eq3.sh`'s two post-push checks. With the route absent that script
prints `runs: version unknown (no WebSocket answer)` and then **skips** the version-MISMATCH and
same-boot-slot checks (`scripts/ota-eq3.sh:111`, `:440`) rather than failing them, so an update
that never became the boot target passes. Confirmed back in service on this board: `sysinfo.version`
= `eqiva-bolt-decide-2026-12-05-12` and `ota_info` = running `app0`, next `app1`.

**The cost of one attached log client, measured on the classic bench board** (`ESP32-D0WDQ6`,
`c8:c9:a3:d1:c3:04`, on `Skynet-bench` at `10.9.30.65`, BLE idle, no lock registered, `eq3_wslog.mjs`
attached for 25 s):

| | no client | one client attached | after detach |
|---|---|---|---|
| `memory.internalFree` | 97,568 B | 96,596 B | 96,904 B |
| `memory.internalLowWater` | 80,856 B | **77,708 B** | 77,708 B |

About **3.1 KB of internal heap at the low-water mark**, against the **9.3 KB** check 40 measured on
the door board (26,204 B → 16,072 B → 6,784 B, with BLE central running). `ws_frames_dropped`
stayed 0. Nine frames arrived in 25 s on an idle board: one `sysinfo`, five `metrics` (the 5 s
status timer) and two `logs` batches — the volume tracks what the board logs, which is why the
per-`STATUS_INFO` line was removed.

**Stack marks in the same window.** `ws_send_task` (created with 4,096 B, `WebServerManager.cpp:356`)
went 3,496 B free → **1,096 B free**, so 2,996 B used: 72 B above this tree's own 1,024 B warning
floor, the same margin `ap_off` was accepted at. It is the tightest mark the WS path has and the one
to look at first if the route ever carries more than a log stream. `log_ws` held 1,340 B free of its
3,072 B. The two WARN frames that arrived were the board's own task-stack report saying
`task IDLE1 has 912 B of stack left, under the 1024 B floor` (and IDLE0): that floor has flagged
`ipc0` and `sys_evt` before, `CONFIG_FREERTOS_IDLE_TASK_STACKSIZE` is IDF's 1,536 B default, and
nothing about the socket makes it new — with `/ws` on, those warnings simply reach the browser now.
They also repeat: 35 of them in one 165 s window on 2026-12-09, at the status timer's 5 s cadence,
because the report is per-task and the margin never changes. Raised rather than filtered —
`sdkconfig.defaults` now sets `CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=2048`, 2 × 512 B of internal heap
for a floor this tree chose, and the warning stays meaningful for every other task. Cost measured on
the classic target: 1,860,528 B → 1,860,720 B (+192 B). **Not flashed, so the raised margin itself is
unmeasured** — and it does not apply to a `sdkconfig.<target>` that already carries an explicit
`…IDLE_TASK_STACKSIZE=1536` until that line is deleted, because a generated config's explicit values
beat the layer files (verified: `reconfigure` left the 1536 line alone; deleting it and reconfiguring
produced 2048).

Flash cost is nil in the sense that the registration code is in the image either way: enabling the
option deletes the two `strcmp`-and-skip blocks, so the app went 1,860,432 B → **1,860,368 B**
(−64 B) in the 1,900,544 B slot, 40,176 B free.

**A toolchain trap, caught before anything was written to the board.** `eq3_build`, which both
`flash-eq3.sh` and `ota-eq3.sh` call, runs `idf.py build`, and that does **not** re-run the kconfig
step when only Kconfig files or `sdkconfig.defaults*` changed: the first build after adding the
option was green while `sdkconfig.pico32` still carried the Dec 6 config, with
`CONFIG_EQIVA_SERVE_WS_ROUTE` absent from it and from `build-pico32/config/sdkconfig.h`. Same family
as the stale `spiffs.bin` those scripts already refuse — a build that succeeds and does not contain
the setting you just made. Fixed in `scripts/_eq3_idf.sh`: `eq3_build` now compares every
`Kconfig*` and `sdkconfig.defaults*` against `build-*/config/sdkconfig.h` and runs `reconfigure`
first if any is newer.

**Still not measured:** the browser path. The blank-first-portal-load fault survives this route
being off, so it is not caused by it, but no phone load of the portal with the socket attached has
been re-run on this board since 2026-12-06. Neither has the WS path been enabled where it would
matter most — a BLE session running on the door board — and that is deliberate.

### The radio task stacks raised, and what the board says afterwards

Owner's decision: take all three. Applied 2026-12-06, in `sdkconfig.defaults` (so every target
inherits them), in the two generated per-target files that would otherwise have kept the old
numbers (`sdkconfig.pico32` also carries the deprecated `CONFIG_IPC_TASK_STACK_SIZE` alias), and
in `main/HardwareManager.cpp` for `hw_event_task`.

| task | stack before → after | free before → free after |
|---|---|---|
| `ipc0` | 1,024 → 3,072 | **312 B → 2,360 B** |
| `ipc1` | 1,024 → 3,072 | **464 B → 2,512 B** |
| `nimble_host` | 4,096 → 5,120 | **692 B → 1,696 B** |
| `hw_event_task` | 3,580 → 5,120 | **564 B → 2,100 B** |

Measured on the same board, 46 s after boot, station-only, BLE idle, `/ws` detached. The *usage*
is unchanged (`ipc0` still consumes 712 B, `nimble_host` 3,424 B, `hw_event_task` 3,020 B) — only
the headroom moved, which is the point: the numbers that were 312 B from a stack overflow are now
2.3 KB from one. Cost, measured: `internalFree` 68,156 → **61,688 B** (6,468 B, against the 6,660 B
budgeted), `internalLargestBlock` unchanged at 30,720 B.

What is left under this tree's 1,024 B floor afterwards, worst first:

```
IDLE1      912 B of CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=1536   → 624 B used
IDLE0      916 B of 1536                                       → 620 B used
sys_evt    968 B of CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=3584 → 2,616 used
```

The floor check prints only the single worst task, so the console warning has not gone away — it
now names `IDLE1`, which ESP-IDF deliberately sizes small. Either raise
`CONFIG_FREERTOS_IDLE_TASK_STACKSIZE` to 2,048 (cost 1,024 B for both cores) or exempt the idle
tasks from the floor check; which is correct has not been decided.


What was ruled out before and during those changes, each by measurement rather than by reading:

- **10 simultaneous requests** (all five assets, three status calls) against an idle board: every
  one returned complete, `200`, and the console printed **nothing** — no purge, no send error. The
  slowest took 2.92 s, which is the per-chunk 5 ms sleep serializing them
  (83,472 B = 21 chunks = 105 ms of sleep per asset, on a single httpd task).
- **Heap is not the fault** for the truncated asset: at the failure the board had
  `free heap: 48,320`, and a desktop client pulled 83,472 B in 0.40–0.58 s, three times clean.
- **BLE was not the trigger** in the captured failures: the window 18:21:40–18:22:12 contains no
  BLE line at all.
- **A stalled client is sufficient** to produce it: a client that sets a 2 KiB `SO_RCVBUF` and does
  not read for 30 s (`/tmp/eqiva/stall_client.py`) got 40,135 B of 83,472 while the board logged
  `error in send : 11` → `500 … "TLS send error"` → `uri handler execution failed`, the same three
  lines the phone produces. That is the mechanism; it does not say why the phone stalls that long.

### The worst thing in that console, found while reading it: the radio's own tasks are out of margin

`GET /eqiva/status` on the bench board, 19:33 (STA only, BLE idle, `/ws` detached), every task's
worst-ever free stack, worst first:

| task | free | its configured stack |
|---|---:|---|
| `ipc0` | **312 B** | `CONFIG_ESP_IPC_TASK_STACK_SIZE=1024` |
| `ipc1` | **464 B** | same, one per core |
| `hw_event_task` | **564 B** | created with 3,580 B (`HardwareManager.cpp:349`) |
| `nimble_host` | **692 B** | `CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE=4096` |
| `IDLE0` / `IDLE1` | 912 / 916 | `CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=1536` |
| `sys_evt` | 972 | `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=3584` (already raised from IDF's 2304) |
| `btController` | 1,028 | |
| `log_ws` | 1,332 | the WS log sink's task, now with no route to serve |
| `httpd` | 3,396 | 8,192 |
| `eqiva_ble` | 8,748 | |

Seven tasks sit under this tree's own warning floor (`memdiag::kStackWarnBytes` = 1,024 B), and the
floor check only ever prints the worst one, which is why the console repeated one line 28 times:

```
19:24:44 [W][WebServerManager] task ipc0 has 312 B of stack left, under the 1024 B floor:
         the next deeper call path corrupts memory rather than failing
```

Why this one matters and is not a number to shrug at: `ipc0`/`ipc1` are the tasks `esp_wifi` runs
its work on, and this fork is what switched on `CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y` with a NimBLE
central — coex arbitration makes that call path deeper than on a Wi-Fi-only HomeKey board, and
1,024 B is still ESP-IDF's default there. The same tree already raises
`CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE` to 3,584, so the class of problem is known here; this
instance of it is untouched. Whether it caused any of the `error in send : 11` failures is **not
established**; what is established is that the tasks carrying the radio are inside 312 B and 464 B
of their stacks on a tree whose own comment says the next deeper path "corrupts memory rather than
failing".

Other things in the same 19:24–19:30 console, with counts:

- `error in recv : 104` ×17 — portal browsers resetting their connections mid-load; expected.
- `error in send : 11` ×2, `500 … "TLS send error"` ×1, `uri handler execution failed` ×1 — the
  stalled-send path, unchanged by the two knobs.
- `[E][wifi] sta is connecting, cannot set config` then `[E][ARDUINO] STA clear config failed!
  0x3006` — the Wi-Fi test/save path clears the station config while the station is connecting
  (`WebServerManager.cpp:1721` calls `WiFi.disconnect()`): `ESP_ERR_INVALID_STATE`, refused rather
  than harmful, but it is a call made at the wrong moment.
- `[W][NimBLE] Failed to persist local IRK (rc=8)` ×2 — the BLE identity is not stored; on a
  central-only build with SM off it is hard to see what breaks, so it is recorded, not explained.
- `[W][phy_comm] Clear the flag of Bluetooth before it's set` ×2 — ESP-IDF's PHY/coex ordering
  complaint, where Wi-Fi and Bluetooth bring-up interleave.
- `HTTP server started, free heap: 25,340` with the setup AP up, `47,536` station-only after the
  hand-over reboot; `internalFree` 68,156 with `internalLargestBlock` 30,720.

### `sys_evt` again, 2026-12-06 late evening: the same task, 804 bytes, and what it cost to fix it

The bench board's console, 21:19–22:08 while the door was being worked at the door:

```
21:19:19 [W][WebServerManager] task sys_evt has 900 B of stack left, under the 1024 B floor
22:07:26 [W][WebServerManager] task sys_evt has 804 B of stack left, under the 1024 B floor
```

76 of those lines before the flash — 48 at 900 B, 28 at 804 B, always the same task, one per
`/eqiva/status` read because the floor check prints only the worst task. So the usage grew past
the 3,584 B that the 2026-12-06 A/B had already raised (2,616 B used then, 2,780 B used now),
which is the number this knob is set from. Raised to 4,608 in `sdkconfig.defaults` and in the
board configs; measured on the board before and after one OTA:

| task | before | after |
|---|---:|---:|
| `sys_evt` | **804 B** | **1,988 B** |
| worst task the floor check names | `sys_evt:804B` | `IDLE1:912B` |
| floor warnings in the console | 76, all `sys_evt` | 8, all `IDLE0`/`IDLE1` |
| `internalFree` at the same moment | 61,348 B | 60,276 B |

The cost is 1,072 B of internal heap, and the warning moved rather than disappeared: what it
names now is `IDLE0`/`IDLE1` at 912 B of `CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=1536`, which is
ESP-IDF sizing the idle tasks deliberately. Raising them (1,024 B total, two cores) or exempting
them from the floor check is still the open decision recorded above, not a new finding.

That flash is also the first one where the version could not be the evidence: a day of work in
this tree is uncommitted, so `git describe` still answered `eqiva-bolt-decide-2026-12-05-8-` for
both the running image and the new one, and the push needed `--allow-same-version`. What
identifies the image instead is its build time (`21:58:33`) and the two behaviour changes below.

## Wi-Fi-loss recovery, ported 2026-12-09: what is checked, and what the bench still has to answer

The feature from HomeKey-ESP32 (`b5711da`, plus `1bf83a5` for making the portal findable) is in
this tree, ported through `patch-recover-from-wifi-loss.md`. It closes the gap recorded as check 30:
`conn_cb(0)` had exactly one caller, so a lock that lost its station never raised its own access
point and a sealed enclosure stayed unreachable.

Everything below is **what the host suite covers and what it does not**. Nothing in this section is
a bench measurement, and the honest column is: no board has run this yet.

What the port does, in one paragraph: `loop()` ticks a watchdog while HomeSpan is being polled;
continuous station downtime past `apOnWifiLossGraceSeconds` (120 s default) asks for the setup
access point on its own 8 KiB task; once `start_setup_ap()` has stopped the polling, the only
portal decision left is whether an idle portal may reboot the board onto its stored credentials,
after `apPortalTimeoutSeconds` (120 s default) of no web activity.

What was **deliberately not taken from the guide**, each for a reason this tree already paid for:

- the guide's portal body (pinned channel 11, `WIFI_MODE_AP_STA`, no TX cap) is not used. The entry
  goes through this fork's `start_setup_ap()`: channel picked by listening, 15 dBm, HT20, 8 KiB task.
  BENCH 18 measured the guide's configuration as inaudible to iPhones.
- `status == 1` as the "connected" test. HomeSpan reports `(connected + 1) / 2`, so that test misses
  every reconnect after the first — the bug `main.cpp:402-406` already fixed. The fork's
  `status != 0` is kept.
- **the idle reboot applies only to a portal the watchdog raised.** The guide times out *the*
  portal. This fork deleted four clocks on 2026-12-03 (12 s, 45 s, 300 s, and an activity
  extension) because each one closed a live setup network under someone who was still working, twice
  in one day. An onboarding or **Misc → Start AP** network still ends only on the browser's
  `POST /setup/finish`. The `raisedByWatchdog` flag in `decideExit()` is that decision, and it is
  the first check in the suite.
- the guide's `dns_server` reply hardening and `WebServerManager::end()` teardown fixes are already
  in this tree, so they were not re-applied. What was missing and is now added: the access point's
  DHCP lease names itself as the resolver (`esp_netif_dhcps_option(DOMAIN_NAME_SERVER)` **and**
  `esp_netif_set_dns_info(ESP_NETIF_DNS_MAIN, ap-ip)` — the option alone hands out an empty list),
  `start_captive_portal()` refuses to start a second responder, and `dns_server.c` retries a failed
  `bind()` instead of falling into `recvfrom()` on a socket that owns no port.

Measured on the host: `testWifiLossRecovery` adds 28 checks to the host suite — **383 checks /
0 failures** (baseline before the change: 355 / 0). The web suite is unchanged and passes: 3 suites,
98 checks.

Measured on a classic bench board, 2026-12-09: `ESP32-D0WDQ6` rev v1.0, 4 MB (`manufacturer 5e`,
`device 4016`), MAC `c8:c9:a3:d1:c3:04`, `/dev/cu.wchusbserial203440` — a different classic board
from the PICO-D4 of the "first boot" section above (`30:83:98:c6:18:64`, `wchusbserial20320`). It
arrived carrying `with_ota.csv` (app slots 1,966,080, littlefs 131,072) and went onto
`with_ota_4mb.csv`, which is a layout change, so the whole set was written: bootloader, partition
table, `otadata`, app, littlefs — each hash-verified by esptool. App image `0x1c6320` =
**1,860,384 B in the 1,900,544 B slot, 40,160 B (2 %) free**, patch included. The NVS region was
then erased on request (`erase_region 0x9000 0x10000`), which is what makes the boot below worth
reading: no stored credentials, no saved config, no pairing.

```
[4341][W][phy_init] failed to load RF calibration data (0x1102), falling back to full calibration
[9497][I][Main] Setup AP channel: choosing channel 6 (19 networks heard)
[9728][W][Main] Access point was offering a DNS server: 0 (UNKNOWN ERROR)
[9742][W][Main] Access point now offers itself (192.168.4.1) as the DNS server: 1 - stop UNKNOWN ERROR, option UNKNOWN ERROR, dns info UNKNOWN ERROR, start UNKNOWN ERROR
[9775][I][Main] Setup access point HK_A3D1C306 at 192.168.4.1
[9789][I][Main] AP state (at start): mode=2 channel=6+0 proto=0x07 clients=0 tx=78 quarter-dBm
[9796][I][example_dns_redirect_server] dns_server stack after setup: 4504 B of its stack still unused
[9845][I][WebServerManager] LittleFS mounted: 192512/262144 bytes
[9872][I][WebServerManager] HTTP server started, free heap: 63184
[9902][I][mem] task ap_start ends with 3972 B of its stack unused
```

What that answers, and what it does not:

- **The lease fix was needed, and it took.** The first lease line is the state as found: the access
  point was offering **no** DNS server. After the fix the read-back is `1` with `192.168.4.1` as the
  resolver. Whether a phone reaches the portal by name on this board is still a phone question and
  this run does not answer it.
- **`esp_err_to_name()` is dead in these builds, so the lease line now prints numbers.**
  `CONFIG_ESP_ERR_TO_NAME_LOOKUP=n` in `sdkconfig.defaults` (a size cut, on both bench targets)
  makes it answer `UNKNOWN ERROR` for every code, `ESP_OK` included — that is why both quoted lines
  read that way. Both now log the numbers, with a plain verdict suffix when the read-back offer flag
  is not 1. Older lines in `main.cpp` still name errors this way and say nothing.
- **`ap_start` has room.** The entry work — scan, `softAP`, DNS responder, DHCP option dance,
  web-server restart — ends with 3,972 B of its 8 KiB unused. That is the task this tree put in
  place of `hs_cmd`'s 4 kB for that work, and the margin is now measured.
- **`ipc0` did not trip in this run.** No floor warning appears in the capture, and the floor check
  names the worst task, so the worst task stayed above the 1,024 B floor through an access-point
  bring-up that includes the DHCP dance. One board, one run: it does not retire the 312 B margin of
  2026-12-06.
- **No reboot line, correctly.** This access point came from HomeSpan (no stored credentials), so
  `raisedByWatchdog` is false and no clock owns it — nothing printed about a timeout, nothing
  rebooted. That is the fork's deviation from the guide, working as intended.

Answered by the run recorded below (2026-12-09), in the order they were met:

1. **Yes.** `Uplink down for 120 s - the uplink stayed down.` came 120.04 s after the drop, and a phone
   associated with the SSID it raised and was answered by the responder and the captive redirects.
2. **Yes, and only when it should** — one reboot at idle 120 s, and the next boot carried
   `The portal watchdog has rebooted this board since the link last came up.`, which is the only thing
   that can tell this restart from a web-UI reboot (`esp_reset_reason()` cannot). It asked 37 times
   before the one-shot was added; see the wart below.
3. **As far as a console can answer it:** the joined phone reached the responder (~40 queries) and got
   `302`s for `/`, `/apple-touch-icon-precomposed.png`, `/apple-touch-icon.png` and `/favicon.ico`.
   Whether its portal window actually rendered is not visible from here.

Still unanswered:

4. Whether a HomeKit pairing or a battery costs anything across an outage: while the portal is up,
   HomeSpan is not polled, so the accessory is offline to the house by construction. Whether that
   leaves anything stale in Home after the board comes back has not been looked at.
5. The "never a second portal in one boot" guard was never challenged, because nothing asked for a
   second one, and a save or an OTA in progress was never tested as a hold.
6. Whether the raise works the same on an S3 board, and what it costs there — the run below is a
   classic ESP32.

One deviation from the guide's own rule set, stated rather than hidden: the guide wants every
diagnostic at `ESP_LOGW` or above. Every *action* here is `W` or `E`. The reasons a reboot is being
*held* are `ESP_LOGD`, and printed only when the reason changes — "the portal has web activity in
it" is true on nearly every tick of a portal someone is actually using, and at 20 Hz it would bury
the one line that matters.

### The outage ran by itself, end to end — 2026-12-09, and a 37-line wart it exposed

Items 1, 2 and most of 3 from the list above are now answered. The uplink was paused deliberately
on the classic bench board (`c8:c9:a3:d1:c3:04`, running the app OTA-pushed earlier the same day),
with the console read passively and never resetting the chip. Device uptimes:

| | |
|---|---|
| `136284` | `[wifi] bcn_timeout, ap_probe_send_start` — the station notices |
| `138791` | `[wifi] ap_probe_send over, reset wifi status to disassoc` — downtime starts here |
| `141248`…`238558` | eight `Wi-Fi disconnected: 201 (NO_AP_FOUND)` — HomeSpan's own retries, and the clock does **not** move on them |
| `258835` | `Uplink down for 120 s - the uplink stayed down.` — **120.04 s** after the drop |
| `264107` | `Setup AP channel: choosing channel 6 (8 networks heard)` |
| `264355` | `Access point now offers itself as the DNS server: offered=1 resolver=192.168.4.1 (stop 0, option 0, dns info 0, start 0)` |
| `264383` | `Setup access point HK_A3D1C306 at 192.168.4.1` — 5.5 s of bring-up, `ap_start` with 4,144 B of its 8,192 B unused |
| `264483` | `HTTP server started, free heap: 46456` |
| `264515` | `Captive portal started as HK_A3D1C306; rebooting back to credential retries after 120 s idle.` |
| `353768`…`374418` | a phone joins (`36:7a:d0:3b:f1:8a`, `192.168.4.2`), the responder answers ~40 queries, and `/`, `/apple-touch-icon-precomposed.png`, `/apple-touch-icon.png`, `/favicon.ico` are each `302` to the portal; the phone leaves, reason 8 |
| `487577` | `Portal up for 223 s with no web activity (idle 120 s) - rebooting to retry stored credentials.` — once |
| `487581` | `Ending the setup access point: the portal sat idle and the stored credentials are worth retrying` |
| `489594` | `task ap_off ends with 1120 B of its stack unused` (2,976 of 4,096 used, 96 B above the floor) |
| `489600` | `rst:0xc (SW_CPU_RESET)` — 2.019 s after the decision, which is `AP_TEARDOWN_FLUSH_MS` |
| `845` (new boot) | `The portal watchdog has rebooted this board since the link last came up.` |
| `8121` | `Uplink is back; the portal watchdog marker has been cleared.` — re-associated at 6,941, `sta ip: 10.9.30.65` again |

Pause to back-online: **358 s** — 350.8 s from the drop to `rst:0xc` plus 6.9 s of new boot to
re-association. No stack-floor warning appeared anywhere in the portal entry, which
answers the `ipc0` margin question that row 43 had left open. Item 3 is answered as far as the
console can answer it: the joined phone reached the responder and got redirected; whether its portal
window actually rendered is not visible from here. Item 4 (what an outage leaves stale in Home) is
still open.

**`/ws` survived the outage cleanly**, which matters because it was re-enabled the same day: the
browser's socket died with the route (`error in recv : 113`, then
`httpd_ws_send_frame_async: Failed to send WS header`) and the server logged
`Removed WebSocket client fd=53, remaining: 0` — no leak, and the 5 s status timer stopped with it.

**The wart: the reboot decision logged 37 times.** The run above shows one line because the code was
fixed between the two runs; the earlier run (log level set to WARN, so only the WARN lines survived)
printed:

```
[596985][W][Main] Portal up for 120 s with no web activity (idle 254 s) - rebooting to retry stored credentials.
[597043][W][Main] Portal up for 120 s ... (×37, 56 ms apart)
[599003][W][Main] Portal up for 122 s with no web activity (idle 256 s) - rebooting to retry stored credentials.
```

`portal_watchdog_tick` runs at 20 Hz and `decideExit()` is a pure function of the present moment, so
every tick inside the 2 s `AP_TEARDOWN_FLUSH_MS` window answers `Reboot` again: 37 WARN lines, 37
`open`/`set`/`commit`/`close` cycles on the reboot marker's NVS key, and 37 credential reads plus
controller snapshots. `end_setup_ap()`'s `apTeardownRunning` guard covers only its own work — it
answers *before* that function's log, which is why it never covered the tick's. Fixed with a
one-shot (`s_portalRebootAsked`) cleared on any pass that returns `Hold` and on each new portal, so
a teardown that fails to schedule is still retried; `end_setup_ap()` now returns whether a teardown
is in flight so the latch knows the difference. The pure decisions are untouched, so
`testWifiLossRecovery` still covers them — the latch lives in `main.cpp`, out of reach of the host
suite, which is why its proof is the single line above rather than a check count.

**The idle arithmetic, corrected against the run.** The idle stamp is not reset when the portal comes
up, so on a board nobody has browsed it is already satisfied and the portal's life is
`AP_PORTAL_TIMEOUT_S` (120 s) from the moment it appears. The doubled window applies only while a
client is associated, and the portal can never reboot before it has been up 120 s either way. The
comment in `defaults.h` claimed "120 leaves four quiet minutes"; it now says what the run showed. The
measured case sits between the two: the phone's probes re-armed the clock until 365,993, the phone
left at 374,418, and the reboot came at 487,577 — idle 120 s, portal up 223 s.

**A log line that lies at exactly the wrong moment** (also fixed): `Restarting; the board will be at
0.0.0.0`, because it prints `WiFi.localIP()` and the watchdog path exists precisely to handle a board
with no station address. It now names `WiFi.softAPIP()` when there is no station address.

**One caveat about the capture.** It opens mid-line, and the first fragment carries an uptime
(`1042263`) larger than the window that follows it, so a boot happened between them that the log does
not contain: the boot that *raised* this portal has no banner in this file. The boot *after* the
watchdog reboot does, and it is `ELF file SHA256: f5152276f…` — the image pushed over the air earlier
that day, which is the one carrying the one-shot below. The single decision line at `487577`, with
nothing repeated in the 2.019 s before `rst:0xc`, is what the latch was meant to produce, and it is
directly observed.

Not exercised by this run: the "never a second portal in one boot" guard was never challenged, because
nothing asked for a second one, and a save or an OTA in progress was never tested as a hold.

## Lock battery

Idle current and the battery drain across an idle period versus a 300 s polling
period, with the lock firmware version recorded next to each figure.
