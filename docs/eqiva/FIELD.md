# At the door: milestone 1 in the field

One-handed procedure. Everything is either pasted from the phone or a single
keystroke. Run the commands from the repository root:

```sh
cd ~/Dev/GitHub/eqiva-eq3-homekit
```

## 0. Before leaving

- Board flashed with the current `eqiva` build: `./scripts/flash-eq3.sh` builds,
  verifies the image offline (fresh, complete, self-consistent) and flashes the
  app **and** the web assets; esptool reads each region back. `--verify` does the
  checks without opening a port. Then confirm the board itself is answering and
  forget-verified clean, if the point of the trip is pairing:
  `./scripts/status-eq3.sh` answers with `reg=false conf=false pend=false`.
- Power: a USB power bank (no laptop cable needed), or the laptop's USB if you
  also want the console log. The board joins the saved Wi-Fi on its own; it
  does not need the phone nearby, only the laptop on the same network.
- Optional console capture, only with the laptop cable attached. Start it
  **before** the run, because opening the port resets the board once:

  ```sh
  ~/.espressif/python_env/idf5.5_py3.14_env/bin/python scripts/eqiva_console.py 600 --reset \
    > /tmp/eqiva/tinys3_boot.log 2>&1 &
  tail -F /tmp/eqiva/tinys3_boot.log
  ```

## 0a. Will this board ever lock the door by itself?

No, and it is now a switch rather than a property of the code. Check it any time:

```sh
curl -s http://10.9.30.144/eqiva/status | jq .autoActuation
```

`false` is the shipped default. At `false`, a target state coming from the lock
layer - the boot notification, the momentary re-lock timer, the NFC
`lockAlwaysLock` option - buys a **read** and nothing else, and the log says so:

```
[W][EqivaCtrl] Auto-actuation is OFF: a target state from the lock layer only refreshes what we report, the board does not move the bolt on its own
[W][EqivaCtrl] Lock layer asked for locked; auto-actuation is off, so this is a read, not a command
```

Every bench line ends with `auto=off` so it is visible without asking.

Why this exists: before the flag, the inherited lock layer published
`targetState=LOCKED` at every boot, our reconcile obeyed it, and a board that had
just been flashed, had its serial port opened, or hit a watchdog **locked an
unlocked door about twenty seconds later**. Two real lockings on 2026-12-02 were
that. See `docs/eqiva/BUILD_RECORD.md`.

If the bolt still moves on its own with `autoActuation:false` and nobody has sent
a command, it is the **lock's own** auto-lock, configured in the vendor app, not
the board - and the board's log will show that as a read that found the bolt
already where it wasn't before.

For someone who does want board-driven re-locking, deliberately:

```sh
curl -s -X POST http://10.9.30.144/eqiva/settings -H 'Content-Type: application/json' \
  -d '{"autoActuation":true}'
```

That is opt-in, persisted in NVS, logged as `ENABLED` at every boot, and it also
enables HomeKit-originated target states once those are wired up.

## 1. Find the board

```sh
./scripts/status-eq3.sh
```

Resolved from `EQ3_HOST`, then `~/.eq3host`, then the last `sta ip:` seen in the
boot log, then one scan of the local /24. If you moved to another network and
the scan misses it: `EQ3_HOST=10.9.30.x ./scripts/status-eq3.sh`.

Expect `reg=false conf=false pend=false state=never`.

## 2. Get the Key Card onto the laptop

On the phone, in the eQ-3 app: open the lock → Key Card / share → **copy** the QR
payload. The payload is `M<12 hex address>K<32 hex card key><10 char serial>`;
real cards carry a serial like `AAA0000000`. The example below is **synthetic** (an all-zero
address, a counting card key, a placeholder serial): it shows the shape and nothing else, so
no real credential lives in this guide or in its history.

```
M001A22000000K000102030405060708090A0B0C0D0E0FREI0000000
```

The **short code printed under the QR** (`AAA0000000`) is only the serial: it
carries no card key, so the scripts refuse it. Copy the QR payload, not the
printed line. `pair-eq3.sh` reads the clipboard itself.

## 2a. Pairing from the phone alone, no laptop

The board's access point exists for one thing: getting the Wi-Fi credentials into a
board that has none. Once the landing page has reached the browser, that access point
closes - registered lock or not - and everything else happens on the board's address on
your network. **Walked end to end on a phone, twice** (bench, 2026-12-03, console
attached; the second run is timed in BENCH check 29), so the sequence below is what the
person saw, not what the code is expected to do. What the phone sees, in order:

1. Bring the **board** to the lock - the board does the Bluetooth, roughly a metre
   or two away. The phone only has to be talking to the board.
2. Join the board's access point (`HK_…`, password from **Misc** if you changed it).
   iOS opens its own portal window.
   The access point is up at boot whenever the board holds no Wi-Fi credentials - a fresh board,
   or one after **Reset Wi-Fi** - and that is the designed path, not a fault (BENCH check 30). A
   board that already has credentials boots as a plain station with no access point at all;
   **Start AP** in the web UI raises one without forgetting your network.
3. Enter the home Wi-Fi credentials and save. **Wi-Fi setup complete.** and one link:
   **Continue to main setup**. Tap it and accept iOS's **Open in Safari**.
   - It points at `http://192.168.4.1/eqiva?continue=1`, and both halves of that are
     forced. **The access point's address**, because the board does not forward between
     its two interfaces, so while the phone is still on the setup access point the
     home-network address is not reachable from it at all - a link to `http://<board-ip>/`
     is a page that never loads (measured at the door, 2026-12-03). **`/eqiva`**, because
     over the access point that is the only path that serves the app: the captive route
     table answers `/` with a 302 back to the portal (iOS depends on that for the portal
     window) and lists `/captive-portal` and `/eqiva` as the only app shells. A link on `/`
     lands you back on the portal and never asks the board to finish (measured the same
     day: `'/?continue=1' answered as captive (302 to the portal)`, access point still up).
   - **The tap is the hand-off; nothing else can be.** A page that navigates itself stays
     inside iOS's captive window - measured the same day, a page reached by the page's own
     countdown redirect still read `captive.apple.com` / **Captive Wi-Fi**, and that window
     closed when the access point closed. So there is no countdown and no auto-redirect
     here: they cannot reach Safari, and they pre-empt the one gesture that does.
   - The link is the **app itself**, carrying `?continue=1`. There is no waiting page in
     front of it: that was one screen too many, and on a phone a screen that could end up
     stranded with no network.
4. The app, in Safari, is what finishes the setup. It posts `POST /setup/finish` (same
   origin, so it still reaches the board over the access point while that is the only path
   to it); the access point closes, the board restarts as an ordinary station, and your
   phone goes back to your own Wi-Fi. The board's reply names the address to continue on -
   the lease it holds at that moment - and the app waits for that address to answer and
   opens it by itself, saying what it is waiting for. A fresh board is sent on to the lock
   page from there; a board that already has a lock shows its dashboard.
5. Hold the lock's button until it signals registration mode (step 3 below).
6. Tap **Scan Key Card**. The phone's own camera sheet opens. Fill the frame with
   the QR, shoot. The page decodes it on the phone and shows the address and serial
   it is about to register.
7. Tap **Register** and wait for the lock to beep. Once the lock confirms and the
   board has saved the credential, the page reports the user id the lock assigned.
   HomeKit pairing follows on the dashboard, at the same address.

The one case where the access point does not close: a board with no address on your
network - wrong credentials, a DHCP problem, or a deliberate door-only run with no home
network at all. There is no address to hand over to, so the board refuses the finish,
keeps its access point up, and says so; `http://192.168.4.1/eqiva` in Safari still
registers a lock in that state.

Door-only, no home network involved at all: join `HK_…` and open
`http://192.168.4.1/eqiva` in Safari. **Not** `http://<board-ip>`: raising the
access point with `Start AP` drops the board's own Wi-Fi connection: HomeSpan's `A`
command calls `WiFi.disconnect()` whenever credentials are stored, before the access
point comes up (BENCH check 19), so while it is up the home-network address answers
nothing.

Two rules that came from measuring rather than guessing:

- **Do the pairing in Safari, never inside the iOS portal window.** Pressing **Scan
  Key Card** there closed the window and the phone rejoined the home access point
  immediately, so the photo never reached the page; the same control in Safari, on
  the same access point, worked first time. The mechanism is not established - that
  window cannot host the system camera sheet - and the rule holds either way, which
  is why the portal page does Wi-Fi only and hands over to Safari before anything
  else. Links with `target="_blank"` or `target="_system"` do **not** escape that
  window; the hand-off that does work is the board answering Apple's connectivity
  probe as connected, which is what the success panel triggers.
- Misc → **Start AP** raises the setup access point deliberately, and it then stays up:
  nothing in the browser can finish it, because nothing finished is reachable. It ends
  on one event and never a clock - the explicit `POST /setup/finish` from a page that is
  already loaded on the board's own address. It used to end from a status poll as well,
  and that failed at the door (2026-12-03): the reboot was scheduled by a GET, so the
  network went away before the page holding the result had anywhere to go.
- What is **not** true: that it returns by itself whenever the station is down. This
  HomeSpan build only considers it during boot, under its own conditions
  (`components/HomeSpan/upstream/src/HomeSpan.cpp`); a station that drops later leaves
  the board silent at its home address with no access point to fall back on, and a
  dropped station is not reconnected on its own either. Reach such a board at its home
  address, or reboot it, or press **Start AP** from the dashboard if it is still
  answering there. Note what raising it costs: the station interface is dropped, so the
  board is only at `192.168.4.1` (BENCH check 19).

Notes from the way the code is written:

- If the photo is blurred you get *"No QR found in that photo"*, not a spinner.
  Scan again, or paste the payload - the paste box is the fallback that never
  depends on the camera.
- If a lock is already registered, the card says so and **Register** stays
  disabled until you tick *"Register anyway and take another user slot"*. A
  second registration costs a slot in the lock, which is a limited resource.
- Everything on the page is read from the board, so a reload during the camera
  handover loses nothing: the page picks up the registration in progress.
- If the page reports the board is not answering at its address, the router handed
  out a different lease. Read the address from the router's client list, or start
  the access point again (Misc -> **Start AP**) and reconnect.
- Not yet measured: a registration completed from the access point, and Bluetooth
  while the access point is up (BENCH check 12). Expect the session to be at least
  as slow as the 10.8 s measured over the home network, and say so in `BENCH.md`
  if it is worse.

## 3. Put the lock in registration mode

Hold the lock's **open** button about 5 seconds, until it signals. The lock
stays in this mode only briefly, so do this immediately before step 4.

## 4. Pair

```sh
./scripts/pair-eq3.sh
```

What you see, in order:

```
parsed: address=A1B2C3D4E5F6  card key=…  serial=NEQ1234567
board 10.9.30.144  registered=false  pending=false

Put the lock in pairing mode: hold its open button about 5 s until it signals.
Then press Enter to send the registration (Ctrl-C to abandon):
```

Press **Enter**. Then one summary line every 2 seconds until a verdict:

```
reg=true conf=false pend=true state=never addr=a1:b2:c3:d4:e5:f6 user=255 stage=none err=ok ...
reg=true conf=true  pend=false state=never ... stage=done err=ok total=18340ms
PASS credential confirmed: user=2  total=18340ms
     check the eQ-3 app for a new user named ESP_HOMEKIT
```

Typical session: 10–40 s. The script gives up at 180 s
(`EQ3_TIMEOUT=300` to change it).

| What you see | What it means | Do |
| --- | --- | --- |
| `PASS credential confirmed` | the lock accepted the new user | go to step 5, and check the app shows `ESP_HOMEKIT` |
| `FAIL ... stage=scan error=peer-not-found` | the board cannot see the lock | move the board within ~1 m, redo step 3, run again |
| `FAIL ... stage=connect/session-init/...` | link came up, the request did not complete | move closer and retry **once**; nothing was stored, the slot was not burned |
| `UNKNOWN ... kept pending ... run: act-eq3.sh s` | the request reached the lock and the outcome is unproven | **do not pair again**; run `./scripts/act-eq3.sh s` — a second pairing would take a second user slot |
| `does not look like a Key Card payload` | the clipboard did not hold the full payload | copy again from the app; a bare 32-hex key is refused on purpose |

## 4b. CCCD modes, now that the question is settled

The lock enables no notifications for us: it answers with plain ATT Handle
Notifications whether or not the client config descriptor was ever written, and
writing it is the one ATT operation that makes it hang up
(`ATT_INSUFFICIENT_AUTHEN`, then GAP reason `0x20e`). So `skip` is the built-in
default and there is nothing to pass at the door. `-c write` exists only to try a
different lock model; it costs about 350 ms and a refused write.

Every summary line ends with `notify=<n> cccd=<write|skip>`. `notify=0` on a
session that reached the session stage would mean the lock stopped replying, and
that is the line to look at if a future lock behaves differently. With the console
running, one paste gives the whole exchange:

```sh
sed 's/\x1b\[[0-9;]*m//g' /tmp/eqiva/tinys3_boot.log | grep -E 'chr |dsc |-> |<- |link closed|-> ' | tail -25
```

## 5. Prove the credential, without moving the bolt

```sh
./scripts/act-eq3.sh s
```

Expect `PASS status read complete: lock reported locked|unlocked`. This is the
first time the board authenticates with the credential the lock just accepted.

## 6. Prove it survived a reboot

Unplug and replug the board (or tap RESET). Then:

```sh
./scripts/status-eq3.sh
```

Expect `reg=true conf=true addr=<lock mac> user=<n>`. Then run
`./scripts/act-eq3.sh s` again. Do not pair again - a second registration
consumes another user slot on the lock.

## 7. Motion test

Stand where you can hear the bolt.

```sh
./scripts/act-eq3.sh u
```

Expect a motor sound, then `PASS lock reports unlocked`. Then:

```sh
./scripts/act-eq3.sh l
```

Expect `PASS lock reports locked`.

Send `u` again while it is already unlocked: the board reads first, so there is
**no motor sound** and it still reports unlocked. That is the reconcile rule
passing, not a failure, and `cmd=false` on the summary line is what says the board
never asked the lock to move. Two caveats worth knowing while you stand there:

- The read that decides happens **inside the same session** as the command now, not
  in a session of its own. So one request is one scan, one connect, one
  `action=` figure, and there is no second scan that can fail as
  `scan/peer-not-found` after a good read.
- `Opened` does not count as unlocked for that decision. If the lock answers
  `Opened`, an unlock is still issued - deliberately, because the lock's word for
  the door having been opened is not its word for the bolt being free.
- If `UNKNOWN ... reported status is ...` appears, the command reached the lock and
  the bolt came to rest somewhere other than where it was asked. Look at the bolt
  and note the line. (That branch had been dead: the script compared the finished
  stage against `done` while the board says `none`, so a wrong end position surfaced
  only as a bare TIMEOUT. Fixed 2026-12-03.)

The two new summary fields are the fastest way to tell three different faults apart,
and they are worth reading from the first run:

| line says | what happened | what it means |
| --- | --- | --- |
| `cmd=false` | nothing was sent | the board read the bolt already where you asked. Correct, silent, no motor |
| `cmd=true motion=false` | asked, no `Moving` report ever | the lock took the command and the bolt never started. Hardware, credential or position - not waiting policy |
| `cmd=true motion=true` + wrong end position | asked, it moved, ended elsewhere | the lock actuated into a position nobody asked for |

Expect an actuation to take a while, and expect the board to keep watching. This
lock may not start the motor for 5-15 s after the command, and it sends no status
while the motor runs, so the board re-reads through the silence until the bolt
reaches a terminal position (budget: 60 s for a command, 12 s for a plain status
read). A full session is 5-8 s of that; the rest is the lock. **Inside the first 20 s
after the command, a report of the position the bolt was already in is not treated as
the result** - that is what the lock says before it has begun, and treating it as the
verdict is exactly why an unlock used to end as "the lock ended in locked". The
script's own deadline for an actuation is 150 s; a `TIMEOUT` before that is still
worth reporting, and `cmd=`/`motion=` say which kind of timeout it was.

If a job ends while the bolt is still travelling, the worker schedules a follow-up
read 5 s later - up to six of them - and the summary line shows the countdown as
`next=5000ms`. That is what makes the HomeKit state catch up with the bolt within
seconds instead of waiting for the 300 s poll. Space two manual commands about
10 s apart: right after a session the lock stops advertising for a while, and a
command issued immediately fails as `scan/peer-not-found`.

## 8. HomeKit side

The Home app lock state should follow the last verified read. The HomeKit
service and HomeKey NFC path were already known working; what milestone 1 adds
is that the state now comes from a real eQ-3 lock.

Three things to check there, none of which has been done yet on a real lock:

1. **The Home app never shows something meaningless.** HomeKit's `LockCurrentState`
   allows four values: unlocked, locked, jammed, unknown. There is no "in progress",
   and a board that pushes one anyway gets
   `*** WARNING: ... setVal(4) is out of range [0,3]. This may cause device to become
   non-responsive!` in the serial log. If you see that warning, it is a bug worth
   reporting with the log line. While the bolt is travelling the app simply keeps the
   last position the lock really reported.
2. **While a request is in flight the app is allowed to wait.** Unlock from the app,
   listen for the bolt: a gap of several seconds between the tap and the motor is
   normal, and the app showing it as pending during that gap is how HomeKit represents
   a request, not a fault.
3. **A request that fails has to stop waiting.** This is the one to test deliberately,
   because the failure mode is easy to miss: unpower or walk out of range of the lock,
   ask the app to unlock, and watch. The board cannot reach the lock, so it should
   give up and set the state back to what the lock last reported. If the app sits on
   "unlocking" for more than about two minutes, the request was never closed - say so,
   and include whether `/eqiva/status` still answers with `requestedTarget` set.

## 9. Watch the polls

```sh
./scripts/status-eq3.sh -w
```

One line every 3 s until Ctrl-C. Polling runs at `pollIntervalSec` (default
300 s; `POST /eqiva/settings {"pollIntervalSec":60}` to make the door move
faster while you watch).

## What is recorded, and where

- `/tmp/eqiva/eq3_status.jsonl` - every snapshot; the timing and memory tables
  in `BENCH.md` are built from this file.
- `/tmp/eqiva/eq3_cli.log` - every command and its verdict.
- `/tmp/eqiva/tinys3_boot.log` - the console, including the one-line-per-session
  timing record from `EqivaBle`.

## Mistakes worth avoiding

- Do not run the console capture in the middle of a pairing: opening the port
  resets the board, which is how a pending credential gets orphaned.
- Do not re-flash while a session is in flight.
- If something is half-done, clear it deliberately. From a phone, including one
  joined to the board's own access point: **Misc -> Quick Actions -> Reset Lock**,
  which names the lock address and user id in the confirmation before doing
  anything. From a laptop on the same network, the same request:

  ```sh
  curl -s -X POST -H 'Content-Type: application/json' -d '{"confirm":true}' http://<board>/eqiva/forget
  ```

  Either way it only forgets on the board. The lock keeps the user slot until a
  user is deleted in the vendor app.
