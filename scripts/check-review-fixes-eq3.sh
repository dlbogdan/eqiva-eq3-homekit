#!/usr/bin/env bash
# Bench checks for the code-review fixes (CODE_REVIEW_FIX_PLAN.md).
#
#   check-review-fixes-eq3.sh --http          L7: split Content-Length bodies and
#                                             keep-alive reuse on config/EQIVA POSTs
#   check-review-fixes-eq3.sh --config        L17: repeated actions color saves while
#                                             polling /config?type=actions, malformed/
#                                             out-of-range saves rejected without
#                                             reboot, then restores the original config
#   check-review-fixes-eq3.sh --settings      L18: rapidly poll /eqiva/status and
#                                             /debug/watch while toggling persistentLink,
#                                             cccdMode and pollIntervalSec; restores originals
#   check-review-fixes-eq3.sh --destructive --ota
#                                             L1: stalled /ota/littlefs and /ota/firmware
#                                             uploads time out, clear the OTA lock, and
#                                             the LittleFS error path remounts/reports
#
# Each section is labelled and added with its fix. `--http`, `--config` and
# `--settings` are non-destructive: they never reboot or ask the bolt to move.
# `--config` briefly rotates the configured NeoPixel feedback colors (restored at
# the end); set EQ3_CONFIG_TAP_SECONDS=15 and tap NFC tags during the loop to
# exercise the feedback task reading colors while HTTP saves replacements.
# `--settings` restores the original poll interval, persistent-link and CCCD
# settings at the end. `--ota` is destructive: it erases/overwrites the LittleFS
# web partition and writes the inactive app slot, so it needs a spare board and
# the --destructive flag; restore the UI afterwards with
# `scripts/ota-eq3.sh --web-only`.
#
# Options: --host <addr> --destructive
# Environment: EQ3_HOST, EQ3_LOG_DIR (--settings/--ota also read EQ3_USER/EQ3_PASS
# when web auth is on; EQ3_CONFIG_TAP_SECONDS extends the --config save loop)
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/_eq3.sh"
eq3_need curl
eq3_need jq
eq3_need python3

usage() { sed -n '2,/^set -euo/p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//; $d'; }

sections=''
destructive=0
while [ $# -gt 0 ]; do
  case $1 in
    --host)    [ $# -ge 2 ] || { echo "--host needs an address" >&2; exit 2; }
               EQ3_HOST=$2; export EQ3_HOST; shift 2 ;;
    --destructive) destructive=1; shift ;;
    --http)     sections="$sections http"; shift ;;
    --config)   sections="$sections config"; shift ;;
    --settings) sections="$sections settings"; shift ;;
    --ota)      sections="$sections ota"; shift ;;
    -h|--help) usage; exit 0 ;;
    *)         echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
  esac
done
[ -n "$sections" ] || { usage >&2; exit 2; }
case " $sections " in
  *" ota "*)
    [ "$destructive" = 1 ] || {
      echo "--ota is destructive: erases the web partition and writes the inactive app slot." >&2
      echo "Run it only on a spare board, and pass --destructive if that is what you mean." >&2
      exit 2
    } ;;
esac
if [ "$destructive" = 1 ]; then
  echo "WARNING: destructive check selected; use a spare board (web UI assets may be erased)." >&2
fi

host=$(eq3_host) || { echo "no board answering; is it on the network?" >&2; exit 1; }

run_http() {
  local actions
  actions=$(curl -fsS --max-time 5 "http://$host/config?type=actions" | jq -c '.data') || {
    echo "FAIL --http: could not read current /config?type=actions" >&2
    eq3_record "review-fixes host=$host section=http result=fail reason=config-get"
    exit 1
  }

  if python3 - "$host" "$actions" <<'PY'
import json
import socket
import sys
import time

host = sys.argv[1]
actions = json.loads(sys.argv[2])
delay = 0.1


class Conn:
    def __init__(self):
        self.sock = socket.create_connection((host, 80), timeout=10)
        self.sock.settimeout(10)
        self.buf = b""

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass

    def send_split(self, method, path, body=None):
        headers = [
            f"{method} {path} HTTP/1.1",
            f"Host: {host}",
            "Connection: keep-alive",
        ]
        payload = b""
        if body is not None:
            payload = body.encode()
            headers.append("Content-Type: application/json")
            headers.append(f"Content-Length: {len(payload)}")
        head = ("\r\n".join(headers) + "\r\n\r\n").encode()
        self.sock.sendall(head)
        if payload:
            half = len(payload) // 2
            self.sock.sendall(payload[:half])
            time.sleep(delay)
            self.sock.sendall(payload[half:])

    def _read_until(self, marker):
        while marker not in self.buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise AssertionError("connection closed while reading response")
            self.buf += chunk
        end = self.buf.index(marker) + len(marker)
        data, self.buf = self.buf[:end], self.buf[end:]
        return data

    def _read_chunked(self):
        out = b""
        while True:
            line = self._read_until(b"\r\n")[:-2]
            size = int(line.split(b";", 1)[0], 16)
            if size == 0:
                self._read_until(b"\r\n")
                break
            while len(self.buf) < size + 2:
                chunk = self.sock.recv(4096)
                if not chunk:
                    raise AssertionError("connection closed inside chunked body")
                self.buf += chunk
            out += self.buf[:size]
            self.buf = self.buf[size + 2:]
        return out

    def response(self):
        head = self._read_until(b"\r\n\r\n")
        lines = head[:-4].decode("iso-8859-1").split("\r\n")
        parts = lines[0].split(" ", 2)
        if len(parts) < 2 or not parts[0].startswith("HTTP/"):
            raise AssertionError(f"bad HTTP status line {lines[0]!r}")
        status = int(parts[1])
        headers = {}
        for line in lines[1:]:
            key, _, value = line.partition(":")
            headers[key.strip().lower()] = value.strip()
        if "content-length" in headers:
            length = int(headers["content-length"])
            while len(self.buf) < length:
                chunk = self.sock.recv(4096)
                if not chunk:
                    raise AssertionError("connection closed inside response body")
                self.buf += chunk
            body, self.buf = self.buf[:length], self.buf[length:]
        elif headers.get("transfer-encoding", "").lower() == "chunked":
            body = self._read_chunked()
        else:
            raise AssertionError("response has no Content-Length; keep-alive cannot be checked")
        return status, headers, body


def expect(cond, message):
    if not cond:
        raise AssertionError(message)


def status_get(conn):
    conn.send_split("GET", "/eqiva/status")
    status, _, body = conn.response()
    expect(status == 200, f"GET /eqiva/status returned HTTP {status}")
    data = json.loads(body.decode())
    expect(data.get("success") is True, "GET /eqiva/status was not success:true")
    return data


def split_post_and_get(label, path, body, check_response):
    conn = Conn()
    try:
        conn.send_split("POST", path, body)
        status, _, raw = conn.response()
        expect(status == 200, f"{label}: POST returned HTTP {status}: {raw!r}")
        data = json.loads(raw.decode())
        check_response(data)
        # Same keep-alive connection: any unread body bytes left by the handler
        # would be parsed as the start of this GET and break the response.
        after = status_get(conn)
    finally:
        conn.close()
    print(f"ok {label}: split POST accepted and keep-alive GET intact")


init = Conn()
try:
    boot_before = status_get(init)["bootId"]
finally:
    init.close()

split_post_and_get(
    "/eqiva/action",
    "/eqiva/action",
    json.dumps({"action": "status"}, separators=(",", ":")),
    lambda d: expect(d.get("queued") is True and d.get("success") is True,
                     f"/eqiva/action did not queue status: {d}"),
)

split_post_and_get(
    "/eqiva/settings",
    "/eqiva/settings",
    json.dumps({"cccdMode": "skip"}, separators=(",", ":")),
    lambda d: expect(d.get("success") is True and d.get("cccdMode") == "skip",
                     f"/eqiva/settings did not apply skip: {d}"),
)

final_status = split_post_and_get(
    "config/save actions",
    "/config/save?type=actions",
    json.dumps(actions, separators=(",", ":")),
    lambda d: expect(d.get("success") is True,
                     f"/config/save?type=actions did not succeed: {d}"),
)
expect(final_status.get("bootId") == boot_before,
       f"board rebooted during --http (bootId {boot_before} -> {final_status.get('bootId')})")
print("ok no reboot: bootId unchanged")
PY
  then
    echo "PASS --http: split bodies accepted and keep-alive connections intact"
    eq3_record "review-fixes host=$host section=http result=pass"
  else
    echo "FAIL --http: see the error above" >&2
    eq3_record "review-fixes host=$host section=http result=fail"
    exit 1
  fi
}

run_config() {
  if python3 - "$host" <<'PY'
import copy
import http.client
import json
import os
import sys
import time

host = sys.argv[1]


def request(method, path, body=None, timeout=8):
    conn = http.client.HTTPConnection(host, 80, timeout=timeout)
    try:
        headers = {"Content-Type": "application/json"} if body is not None else {}
        conn.request(method, path, body=body, headers=headers)
        resp = conn.getresponse()
        raw = resp.read()
        return resp.status, raw
    finally:
        conn.close()


def expect(cond, message):
    if not cond:
        raise AssertionError(message)


def get_json(path):
    status, raw = request("GET", path)
    expect(status == 200, f"GET {path} returned HTTP {status}: {raw[:200]!r}")
    data = json.loads(raw.decode())
    expect(data.get("success") is True, f"GET {path} was not success:true: {data}")
    return data


def save_actions(actions):
    status, raw = request(
        "POST", "/config/save?type=actions", json.dumps(actions, separators=(",", ":"))
    )
    try:
        data = json.loads(raw.decode())
    except ValueError:
        data = {}
    return status, data, raw


boot_before = get_json("/debug/watch")["bootId"]
original = get_json("/config?type=actions")["data"]
expect(isinstance(original, dict), "actions config data is not an object")
expect(
    any(k in original for k in ("neopixelSuccessColor", "neopixelFailureColor", "neopixelTagEventColor")),
    "actions config has no NeoPixel color maps to rotate",
)

current = copy.deepcopy(original)
tap_seconds = float(os.environ.get("EQ3_CONFIG_TAP_SECONDS", "0") or 0)
started = time.monotonic()
iterations = 0
if tap_seconds > 0:
    print(f"tap NFC tags during the next {tap_seconds:.0f}s save loop...", flush=True)

while iterations < 12 or (time.monotonic() - started) < tap_seconds:
    candidate = copy.deepcopy(current)
    for key in ("neopixelSuccessColor", "neopixelFailureColor", "neopixelTagEventColor"):
        pairs = candidate.get(key)
        if isinstance(pairs, list):
            candidate[key] = [
                [pair[0], (int(pair[1]) + 17) % 256]
                for pair in pairs
                if isinstance(pair, list) and len(pair) == 2
            ]
    # Keep the feedback timings in valid range too, exercising another section
    # field while the color maps change.
    if "neopixelSuccessTime" in candidate:
        candidate["neopixelSuccessTime"] = (int(candidate["neopixelSuccessTime"]) % 60000) + 1

    status, data, raw = save_actions(candidate)
    expect(
        status == 200 and data.get("success") is True,
        f"actions save #{iterations + 1} failed: HTTP {status}: {raw[:200]!r}",
    )
    observed = get_json("/config?type=actions")["data"]
    expect(observed == candidate, f"actions config mismatch after save #{iterations + 1}: {observed}")
    current = candidate
    iterations += 1
    time.sleep(0.05)

print(f"ok rotated actions colors/timings across {iterations} saves; /config?type=actions stayed consistent")

bad_cases = [
    ("malformed JSON", '{"neopixelSuccessTime":'),
    ("wrong type", '{"neopixelSuccessTime":"not-a-number"}'),
    ("out-of-range uint16", '{"neopixelSuccessTime":70000}'),
    ("out-of-range pin", '{"nfcSuccessPin":999}'),
    ("out-of-range color", '{"neopixelSuccessColor":[[0,999],[1,0],[2,0]]}'),
    ("unknown key", '{"definitelyNotAConfigKey":1}'),
]
for label, body in bad_cases:
    status, raw = request("POST", "/config/save?type=actions", body)
    try:
        data = json.loads(raw.decode())
    except ValueError:
        data = {}
    expect(
        status != 200 or data.get("success") is not True,
        f"{label} save was accepted: HTTP {status}: {raw[:200]!r}",
    )
    observed = get_json("/config?type=actions")["data"]
    expect(observed == current, f"{label} save changed the running actions config")
    expect(
        get_json("/debug/watch")["bootId"] == boot_before,
        f"{label} save rebooted the board",
    )
    print(f"ok rejected {label}: HTTP {status}, config unchanged, bootId stable")

status, data, raw = save_actions(original)
expect(
    status == 200 and data.get("success") is True,
    f"restoring original actions failed: HTTP {status}: {raw[:200]!r}",
)
expect(get_json("/config?type=actions")["data"] == original, "restored actions config mismatches original")
expect(get_json("/debug/watch")["bootId"] == boot_before, "board rebooted during --config")
print("ok restored original actions config; no reboot")
PY
  then
    echo "PASS --config: concurrent-safe config saves, rejected bad payloads, no reboot"
    eq3_record "review-fixes host=$host section=config result=pass"
  else
    echo "FAIL --config: see the error above" >&2
    eq3_record "review-fixes host=$host section=config result=fail"
    exit 1
  fi
}

run_settings() {
  if python3 - "$host" <<'PY'
import base64
import http.client
import json
import os
import sys
import threading
import time

host = sys.argv[1]
auth = None
user = os.environ.get("EQ3_USER")
if user is not None:
    pair = f"{user}:{os.environ.get('EQ3_PASS', '')}".encode()
    auth = "Basic " + base64.b64encode(pair).decode()


def request(method, path, body=None, timeout=8):
    conn = http.client.HTTPConnection(host, 80, timeout=timeout)
    try:
        headers = {"Content-Type": "application/json"} if body is not None else {}
        if auth:
            headers["Authorization"] = auth
        conn.request(method, path, body=body, headers=headers)
        resp = conn.getresponse()
        raw = resp.read()
        return resp.status, raw
    finally:
        conn.close()


def expect(cond, message):
    if not cond:
        raise AssertionError(message)


def get_json(path):
    status, raw = request("GET", path)
    expect(status == 200, f"GET {path} returned HTTP {status}: {raw[:200]!r}")
    return json.loads(raw.decode())


def post_settings(payload):
    status, raw = request(
        "POST", "/eqiva/settings", json.dumps(payload, separators=(",", ":"))
    )
    try:
        data = json.loads(raw.decode())
    except ValueError:
        data = {}
    expect(
        status == 200 and data.get("success") is True,
        f"POST /eqiva/settings {payload} failed: HTTP {status}: {raw[:200]!r}",
    )
    return data


def validate_status(data):
    expect(data.get("success") is True, f"/eqiva/status was not success:true: {data}")
    for key in (
        "registered",
        "credentialConfirmed",
        "pendingPairing",
        "pairingInProgress",
        "linkUp",
        "bleHostUp",
        "persistentLink",
        "autoActuation",
    ):
        expect(isinstance(data.get(key), bool), f"/eqiva/status {key} is not a bool: {data.get(key)!r}")
    expect(
        data.get("cccdMode") in ("write", "skip"),
        f"/eqiva/status cccdMode is invalid: {data.get('cccdMode')!r}",
    )
    interval = data.get("pollIntervalSec")
    expect(
        isinstance(interval, int) and not isinstance(interval, bool) and 0 <= interval <= 65535,
        f"/eqiva/status pollIntervalSec is invalid: {interval!r}",
    )
    expect(
        not (data["credentialConfirmed"] and data["pendingPairing"]),
        f"/eqiva/status has both credentialConfirmed and pendingPairing: {data}",
    )
    if not data["registered"]:
        expect(
            not data["credentialConfirmed"] and not data["pendingPairing"],
            f"/eqiva/status unregistered record fields inconsistent: {data}",
        )
    if data["linkUp"]:
        expect(data["bleHostUp"], f"/eqiva/status linkUp true with bleHostUp false: {data}")
    expect(isinstance(data.get("bootId"), int), f"/eqiva/status bootId is invalid: {data.get('bootId')!r}")
    return data


def validate_watch(data):
    expect(data.get("success") is True, f"/debug/watch was not success:true: {data}")
    expect(isinstance(data.get("bootId"), int), f"/debug/watch bootId is invalid: {data.get('bootId')!r}")
    for key in ("linkUp", "bleHostUp"):
        expect(isinstance(data.get(key), bool), f"/debug/watch {key} is not a bool: {data.get(key)!r}")
    if data["linkUp"]:
        expect(data["bleHostUp"], f"/debug/watch linkUp true with bleHostUp false: {data}")
    return data


original = validate_status(get_json("/eqiva/status"))
original_values = {
    "pollIntervalSec": original["pollIntervalSec"],
    "persistentLink": original["persistentLink"],
    "cccdMode": original["cccdMode"],
}
boot_before = original["bootId"]

stop = threading.Event()
errors = []
polls = [0]


def poll_loop():
    while not stop.is_set():
        try:
            status = validate_status(get_json("/eqiva/status"))
            expect(
                status["bootId"] == boot_before,
                f"board rebooted while polling /eqiva/status: {boot_before} -> {status['bootId']}",
            )
            watch = validate_watch(get_json("/debug/watch"))
            expect(
                watch["bootId"] == boot_before,
                f"board rebooted while polling /debug/watch: {boot_before} -> {watch['bootId']}",
            )
            polls[0] += 1
        except Exception as exc:
            errors.append(str(exc))
            stop.set()
            return
        time.sleep(0.005)


poll_thread = threading.Thread(target=poll_loop)
try:
    poll_thread.start()
    for i in range(8):
        post_settings({"persistentLink": (i % 2) == 0})
        post_settings({"cccdMode": "write" if (i % 2) == 0 else "skip"})
        toggled_interval = (original_values["pollIntervalSec"] + (1 if i % 2 == 0 else 0)) % 65536
        post_settings({"pollIntervalSec": toggled_interval})
    stop.set()
    poll_thread.join()
    expect(not errors, f"polling failed during settings stress: {errors[0] if errors else ''}")
    expect(polls[0] > 0, "no /eqiva/status+/debug/watch poll completed")
finally:
    stop.set()
    if poll_thread.is_alive():
        poll_thread.join()
    post_settings(original_values)

restored = validate_status(get_json("/eqiva/status"))
for key, value in original_values.items():
    expect(restored.get(key) == value, f"/eqiva/status {key} not restored: {restored.get(key)!r} != {value!r}")
expect(restored["bootId"] == boot_before, "board rebooted during --settings")
print(f"ok settings stress: {polls[0]} poll cycles, consistent snapshots, originals restored, no reboot")
PY
  then
    echo "PASS --settings: concurrent snapshot/settings polling stayed consistent and restored originals"
    eq3_record "review-fixes host=$host section=settings result=pass"
  else
    echo "FAIL --settings: see the error above" >&2
    eq3_record "review-fixes host=$host section=settings result=fail"
    exit 1
  fi
}

run_ota() {
  if python3 - "$host" <<'PY'
import base64
import http.client
import json
import os
import sys
import time
import urllib.error
import urllib.request

host = sys.argv[1]
bound = 30.0  # server budget is ~15 s (3 x 5 s recv timeout / 15 s deadline)
auth = None
user = os.environ.get("EQ3_USER")
if user is not None:
    pair = f"{user}:{os.environ.get('EQ3_PASS', '')}".encode()
    auth = "Basic " + base64.b64encode(pair).decode()


def request(method, path, data=None, timeout=10):
    extra = {}
    if auth:
        extra["Authorization"] = auth
    if data is not None:
        extra["Content-Type"] = "application/octet-stream"
    req = urllib.request.Request(
        f"http://{host}{path}", data=data, method=method, headers=extra
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, resp.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


def expect(cond, message):
    if not cond:
        raise AssertionError(message)


def fetch_watch():
    status, raw = request("GET", "/debug/watch")
    expect(status == 200, f"GET /debug/watch returned HTTP {status}: {raw[:200]!r}")
    data = json.loads(raw.decode())
    expect(data.get("success") is True, f"/debug/watch was not success:true: {data}")
    return data


def push_probe(label):
    status, raw = request(
        "POST", "/ota/file?path=/assets/l1-ota-probe.txt", b"l1 probe\n"
    )
    expect(
        status != 409,
        f"{label}: /ota/file returned 409; OTA lock was not cleared: {raw!r}",
    )
    expect(status == 200, f"{label}: /ota/file probe returned HTTP {status}: {raw!r}")
    data = json.loads(raw.decode())
    expect(data.get("success") is True, f"{label}: /ota/file probe failed: {data}")
    print(f"ok {label}: fresh /ota/file push accepted (not 409)")


def stalled_upload(label, path, total_len, first_len):
    conn = http.client.HTTPConnection(host, 80, timeout=bound + 5)
    try:
        conn.putrequest("POST", path, skip_accept_encoding=True)
        conn.putheader("Host", host)
        conn.putheader("Content-Type", "application/octet-stream")
        conn.putheader("Content-Length", str(total_len))
        conn.putheader("Connection", "close")
        if auth:
            conn.putheader("Authorization", auth)
        conn.endheaders()
        payload = b"L1" * (first_len // 2) + b"X" * (first_len % 2)
        conn.send(payload)
        started = time.monotonic()
        resp = conn.getresponse()
        raw = resp.read()
        elapsed = time.monotonic() - started
        status = resp.status
    except OSError as exc:
        raise AssertionError(
            f"{label}: no response within {bound + 5:.0f} s ({exc})"
        )
    finally:
        conn.close()
    expect(
        elapsed <= bound,
        f"{label}: failed only after {elapsed:.1f} s (> {bound:.0f} s bound)",
    )
    expect(
        elapsed >= 1.0,
        f"{label}: failed immediately in {elapsed:.2f} s instead of waiting out the budget",
    )
    expect(status == 500, f"{label}: expected HTTP 500, got {status}: {raw!r}")
    data = json.loads(raw.decode())
    expect(data.get("success") is False, f"{label}: expected success:false, got {data}")
    error = str(data.get("error", ""))
    expect(
        "timeout" in error.lower() or "timed out" in error.lower(),
        f"{label}: error does not mention timeout: {error!r}",
    )
    return elapsed, error


boot_before = fetch_watch().get("bootId")

elapsed, error = stalled_upload(
    "/ota/littlefs stall", "/ota/littlefs?skipReboot=true", 65536, 32
)
expect(
    "remount" in error.lower(),
    f"/ota/littlefs error does not report LittleFS remount state: {error!r}",
)
print(f"ok /ota/littlefs stall: HTTP 500 after {elapsed:.1f} s, error={error!r}")
expect(
    fetch_watch().get("bootId") == boot_before,
    "board rebooted during the /ota/littlefs stall test",
)
print("ok /debug/watch answered after /ota/littlefs stall")
push_probe("/ota/littlefs stall")

ui_status, _ = request("GET", "/")
expect(
    ui_status in (200, 404),
    f"GET / after littlefs stall returned unexpected HTTP {ui_status}",
)
if ui_status == 404:
    print(
        "ok UI check: HTTP 404 (partition was erased by the test; "
        "re-push the web image to restore it)"
    )
else:
    print("ok UI check: HTTP 200 (web UI still served)")

elapsed, error = stalled_upload(
    "/ota/firmware stall", "/ota/firmware?skipReboot=true", 65536, 32
)
print(f"ok /ota/firmware stall: HTTP 500 after {elapsed:.1f} s, error={error!r}")
expect(
    fetch_watch().get("bootId") == boot_before,
    "board rebooted during the /ota/firmware stall test",
)
print("ok /debug/watch answered after /ota/firmware stall")
push_probe("/ota/firmware stall")
print("ok bootId unchanged across both stalled OTA uploads")
PY
  then
    echo "PASS --ota: stalled uploads time out, clear the OTA lock and report LittleFS remount state"
    eq3_record "review-fixes host=$host section=ota result=pass"
  else
    echo "FAIL --ota: see the error above" >&2
    eq3_record "review-fixes host=$host section=ota result=fail"
    exit 1
  fi
}

for section in $sections; do
  case "$section" in
    http) run_http ;;
    config) run_config ;;
    settings) run_settings ;;
    ota) run_ota ;;
  esac
done
