# EQIVA protocol notes

Scope: what the firmware assumes about the eQ-3 eqiva Bluetooth smart lock, and
what is still unverified and therefore targeted by the bench milestones.

## Sources and licensing

| Source | Licence | Use here |
| --- | --- | --- |
| `oyooyo/keyble` (JS) | ISC | Protocol structure and the crypto/framing arithmetic. `test/host/gen_vectors.mjs` transcribes its primitives to generate expected bytes; the firmware layer is an independent C++ implementation. |
| `digaus/esphome-components-eqiva` (C++) | ESPHome C++ parts are GPLv3 | Behavioural reference only (GATT flow, pairing button, Bluedroid quirks). **No code copied**: the HomeKey base is MIT and copying GPLv3 C++ would relicense the tree. |
| `mccoy88f/esp32-keyble-ha`, `lumokitho/esp32-keyble` | various | Referenced for short-session behaviour and the historical Wi-Fi/BLE workaround; not used as code sources. |
| `cozmo/jsQR` (npm `jsqr` 1.4.0) | Apache-2.0 (as installed; it was first noted here as ISC, which is wrong) | Web UI only: decodes the Key Card QR **on the phone** so a photo can be turned into the payload without a laptop. Nothing is linked into the firmware and it has no protocol role. |

The whole `components/eqiva` layer is therefore written from the ISC-licensed
description rather than from the GPL port, which keeps the MIT base clean.

## Wire facts used by the implementation

GATT (from the reference clients, service and characteristics by 128-bit UUID):

| Role | UUID |
| --- | --- |
| Service | `58e06900-15d8-11e6-b737-0002a5d5c51b` |
| Write to lock | `3141dd40-15db-11e6-a24b-0002a5d5c51b` |
| Notify from lock | `359d4820-15db-11e6-82bd-0002a5d5c51b` |

Message framing:

- Fragment = 1 status byte + up to 15 payload bytes, short fragments zero padded.
- Status byte: bit 7 = first fragment, bits 0..6 = fragments still to follow.
- Every non-final fragment (either direction) is paced by `FRAGMENT_ACK` (id
  `0x00`) whose data byte repeats the accepted fragment's status byte.
- A secure message body is padded to the length class `8 + 15k`, so
  `messageId + body + counter(2) + auth(4)` is always an exact multiple of 15.

Message ids: `FRAGMENT_ACK 0x00`, `ANSWER_WITHOUT_SECURITY 0x01`,
`CONNECTION_REQUEST 0x02`, `CONNECTION_INFO 0x03`, `PAIRING_REQUEST 0x04`,
`STATUS_CHANGED_NOTIFICATION 0x05`, `CLOSE_CONNECTION 0x06`,
`STATUS_REQUEST 0x82`, `STATUS_INFO 0x83`, `MOUNT_OPTIONS_SET 0x86`,
`COMMAND 0x87`, `ANSWER_WITH_SECURITY 0x81`, `USER_INFO 0x8F`,
`USER_NAME_SET 0x90`. Bit 7 set means the body is encrypted and carries a
security counter plus a 4-byte authentication value.

Session and crypto:

- `CONNECTION_REQUEST` carries the requested user id and a fresh 8-byte local
  nonce; `CONNECTION_INFO` returns the user id the lock will use and its own
  8-byte nonce, and resets both security counters (local starts at 1, remote at 0).
- Outgoing secure bodies are encrypted and authenticated with the **remote**
  nonce and the local counter; incoming ones use the **local** nonce and the
  remote counter, and a counter that does not advance is rejected as a replay.
- Keystream and authentication value are AES-128 ECB encrypt-only constructions
  (tags 9 and 1 over the 13-byte per-message nonce); no block chaining, no AES
  decryption anywhere.
- `PAIRING_REQUEST` (id `0x04`, not a "secure" id) carries a client-chosen new
  user key encrypted under the **card key**, plus the counter and an
  authentication value over `userId || newKey` padded to 23 bytes. It does not
  consume a security counter. Because the lock protects its answer with the new
  key, the session already uses the candidate key before the answer arrives;
  the credential is only reported as registered on `ANSWER_WITH_SECURITY`.
- Registration slot: pairing sends user id 255 and the lock assigns the slot in
  `CONNECTION_INFO`. Setting the user name happens after the answer, via
  `USER_NAME_SET` (0x90) answered by `USER_INFO` (0x8F).
- Commands: `COMMAND` body 0 = lock, 1 = unlock, 2 = open. Acceptance means the
  lock took the command, nothing more - it does **not** mean the motor started.
  The authoritative observation is `STATUS_INFO` (status values 0 unknown,
  1 moving, 2 unlocked, 3 locked, 4 opened; bit flags for battery-low and
  pairing-allowed).
- What the lock knows about its bolt after it loses power, measured 2026-12-05
  (BENCH 40) with the owner at the door: while the cells have been out the lock
  answers `unknown` (`statusRaw 75:01:00:00`) and **no number of status reads changes
  that**. It names an end position only once the bolt has travelled **both**
  directions - one lock and one unlock - and after that both `locked` and `unlocked`
  are reported and commands verify. Before that, `MOVING` (`75:01:01:…`) can appear
  for about 2 s and be followed by `unknown` again: that is the lock losing its
  reference, not the motion reaching an end. Measured over six command sessions:
  `unknown=316-333`, `moving=0-10`, not one terminal position, and the asymmetry
  that `LOCK` produced `MOVING` while `UNLOCK` produced none is still unexplained.
  This is the lock's own behaviour, not a wire problem - what the board got wrong was
  to answer `unknown` with another `COMMAND` every time.
- What a command is followed by, measured 2026-12-02 and inferred from one archived
  run on 2026-12-03. The bolt may not begin moving for 5-15 s after `COMMAND`; the
  lock volunteers nothing while the motor runs, so a quiet window is normal and only
  asking again closes it; and the first `STATUS_INFO` after a command can name the
  position the bolt was already in. The archived figure that gave this away is
  `action=1452 ms`: far too short for a motor with that start delay, and produced by
  code that ended the session at the first resting position it saw and called it the
  verdict. Treat that as **inferred, not measured**: the timing is in the log, the
  "it was the pre-motion position" reading is not. The bench settles it by recording
  the delay between the `COMMAND` line and the bolt visibly starting, and by whether
  `Moving` appears at all (BENCH check 4, and the `motion=` field of the session
  record).
- `OPENED` (4) is not this lock's word for an unlocked bolt; what it means exactly is
  still an open item below. It is treated asymmetrically on purpose: it never
  justifies *skipping* an unlock - a door that has been opened says nothing about
  where the bolt is - but once a command has been sent, an `OPENED` answer is the
  best available evidence that the bolt is not locked and is reported as such. The
  same asymmetry is in `components/eqiva/include/eqiva/motion.hpp` as two separate
  functions, so it cannot be collapsed by whoever next reads it.
- What a `STATUS_INFO` byte 2 does and does not say, measured 2026-12-04 (BENCH 37).
  A bolt turned **by key**, with the motor never used, is reported: a read gave
  `lock=UNLOCKED` with `raw=75:01:0A:00` - byte 2 low nibble `2` = Unlocked. So the
  lock is not blind to mechanical motion, and minutes earlier the same bolt read
  `UNKNOWN` with a successful read (`close/ok`, `notify=3`), which is what put the
  word on the wire. Only nibbles 1-4 are named (moving/unlocked/locked/opened);
  `0` and 5-7 all decode to Unknown, and a healthy reading carries an unnamed bit
  (`0x08`) in that same byte. The raw bytes are now kept with the verdict they were
  decoded from - `StatusInfo.raw`, printed as `raw=` on the session line and exposed
  as `statusRaw` in `/eqiva/status` and the MQTT diagnostics document - because
  before 2026-12-04 an `Unknown` could not be told apart from a value nobody had
  named. No `Unknown` reading has ever been captured with its bytes: the field did
  not exist yet when those two readings were taken.
- GATT subscription, measured and cross-checked. Our NimBLE central: the notify
  characteristic (value handle 1057, properties 0x1a = read|write|notify) has a
  CCCD at handle 1072, and a Write Request to it is answered
  `ATT_INSUFFICIENT_AUTHEN`; the lock then closes the link with GAP reason
  0x20e (`BLE_ERR_CONN_REJ_SECURITY`). The ESPHome reference calls
  `esp_ble_gattc_register_for_notify()` inside `ESP_GATTC_SEARCH_CMPL_EVT` and
  then **immediately** calls `init()`, which starts the nonce exchange; it never
  waits for, examines, or even handles `ESP_GATTC_REG_FOR_NOTIFY_EVT` (its
  `SEARCH_RES_EVT` case is labelled with that event name and does nothing). So a
  refused notification registration does not stop the reference, and a central
  must not treat it as fatal either. NimBLE delivers an incoming ATT Handle
  Notification without any prior local registration while `BLE_SM_LVL` is 0, and
  `ble_gattc_register_for_notification()` is only a convenience that discovers
  descriptors and writes the CCCD - it is not what enables delivery.
- The skip experiment, measured: with the CCCD left completely alone the lock
  still answered - five notifications in one registration session, each a single
  16-byte fragment with status byte 0x80 (first fragment, zero remaining) - and
  the registration completed: `close/ok`, `notify=5`, user id 4 assigned, and a
  new user visible in the vendor app. So notifications are how this lock replies,
  and the CCCD write is not merely unnecessary, it is the one ATT operation that
  makes the lock hang up.
- The value-polling alternative is closed off: the notify characteristic's value
  can be read (properties allow it) but returns sixteen zero bytes, so it carries
  no message. Notifications are the only reply channel on this lock.
- Key Card payload: `M<12 hex address>K<32 hex card key><10 char serial>`.
  Confirmed against two real cards on 2026-12-02 (serials of the form
  `AAA0000000`, not the `NEQ…` used in the host vectors). The short code printed
  under the QR is that serial alone: it carries no card key and cannot be
  paired with.

## Confirmed discrepancies in the references

- The keyble README prints `01:23:56:67:89:ab` for the sample payload
  `M0123456789AB...`, while the reference parser pairs the hex digits and yields
  `01:23:45:67:89:ab`. The parser is authoritative; the host test asserts the
  parser result so a future "helpful" fix cannot reintroduce the README's typo.

## Not established, and how the bench settles it

| Open item | Why it matters | Evidence to collect |
| --- | --- | --- |
| Why the lock closed the link mid-session, just after the pairing answer | The user-name step died there, and knowing how a session ends bounds how fast the next one can start | Message-named log of one session: `-> USER_NAME_SET` with no `<- USER_INFO`, plus `link closed, reason=...` |
| Whether a user name can be set in a fresh session with the new user key | The app lists the credential as an unnamed `user 4` instead of `ESP_HOMEKIT` | One session doing the nonce exchange then `USER_NAME_SET`, expecting `USER_INFO` |
| Meaning of the `ANSWER_WITH_SECURITY` / `ANSWER_WITHOUT_SECURITY` bits | Distinguishing "wrong card" from "pairing mode expired" from "no free slot" | Raw first byte plus lock behaviour per injected case (expired pairing mode, full slot table, wrong card) on the bench |
| Whether any message deletes a user from the lock | Until it exists, "Reset Lock" can only forget on the board: the credential goes, the lock keeps the slot, and a lock has few slots, so repeated re-pairing consumes them. The vendor app deletes users, so the capability exists somewhere | Re-register the same card after a board-side forget and see whether the lock reuses user 4 or assigns a new id; then capture the frames the vendor app sends when it removes a user |
| What `OPENED` (status 4) actually reports - the handle being turned, the door being ajar, or a position the bolt can rest in | It is the one status value that a skip decision and a success decision treat differently, and the difference is only safe if the word means what we assume. If `OPENED` turns out to be a resting position equivalent to unlocked, the skip rule can be relaxed; if it means "the door is open", sending `LOCK` in that state deserves thinking about | Deliberately walk the lock into it at the door: read, open the door by hand, read again, and record what the lock says at each step; then what a `LOCK` command does from it |
| How long after `COMMAND` the motor actually starts, per direction | The whole observation policy rests on it: `motionStartMs` is 20 s because BENCH recorded motion beginning 5-15 s after a command, and inside that window a report of the pre-command position is ignored as a verdict. Too short and a slow start is called a refusal; too long and a real refusal takes 20 s to report | Two actuations per direction with the console attached, recording the `COMMAND` line's timestamp, the first `Moving` report and the moment the bolt is heard or seen to move |
| Lock behaviour on a rejected credential (wrong user key) | Deciding whether a failed session means re-registration or a transient link problem | Connection outcome and any message before teardown |
| State changes while disconnected | Whether an advertisement can trigger a status read instead of waiting for the next poll | Idle advertisement capture on both locks, plus button presses |
| Battery life under periodic polling | Poll interval policy | Idle versus 300 s polling periods with lock firmware version recorded |
| Lock firmware versions in the field | Discovery caching and message-shape assumptions | `bootloader_version` / `application_version` from `CONNECTION_INFO` per lock. **Still outstanding after 37 bench checks**, and it is the cheapest missing evidence here: both locks are in reach, the two facts come off one already-logged frame, and every message-shape assumption in this file is stated for whichever version those two locks run |
