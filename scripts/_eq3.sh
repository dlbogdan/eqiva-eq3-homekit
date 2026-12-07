# shellcheck shell=bash
# Shared helpers for the eq3-* bench scripts. Sourced, not run.
#
# Why a library: all three entry points need the same "find the board, talk to
# it, log what happened" behaviour, and while carrying a laptop and a lock the
# last thing wanted is typing an IP address.

EQ3_LOG_DIR=${EQ3_LOG_DIR:-/tmp/eqiva}
EQ3_HOST_FILE=${EQ3_HOST_FILE:-$HOME/.eq3host}
EQ3_BOOT_LOG=${EQ3_BOOT_LOG:-$EQ3_LOG_DIR/tinys3_boot.log}
EQ3_CALL_LOG=$EQ3_LOG_DIR/eq3_cli.log
EQ3_STATUS_LOG=$EQ3_LOG_DIR/eq3_status.jsonl

# Size in bytes of the partition an image belongs in, read out of a partition table
# CSV: `app` for a built app image (matched on the TYPE column), `spiffs` for a built
# littlefs image (the type there is `data`, so it has to match the SUBTYPE column).
# Prints nothing and returns 1 when the table has no such partition, so the caller
# can tell "no limit here" from a real limit.
#
# Two ways this was wrong while being written: comment lines in these tables start
# with a space, not a #, so a naive /^#/ lets a sentence in a comment match; and
# matching only the type column silently finds nothing for the web image, whose type
# is `data`.
#
# usage: eq3_partition_size <table.csv> <app|spiffs>
eq3_partition_size() {
  local size
  size=$(awk -F, -v want="$2" '
    /^[[:space:]]*#/ { next }
    tolower($2) == want || tolower($3) == want { gsub(/[[:space:]]/, "", $5); print $5; exit }
  ' "$1")
  case $size in
    0x[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F]*) printf '%s\n' "$(( 16#${size#0x} ))" ;;
    *) return 1 ;;
  esac
}

eq3_need() {
  command -v "$1" >/dev/null 2>&1 || {
    echo "missing dependency: $1" >&2
    return 1
  }
}

# Prints the candidate board addresses, best guess first:
#   1. EQ3_HOST, for when you already know it
#   2. the address that last answered, kept in ~/.eq3host
#   3. the lease the board reported in its own boot log
eq3_candidates() {
  local seen=' '
  local host
  for host in "${EQ3_HOST:-}" "$(cat "$EQ3_HOST_FILE" 2>/dev/null || true)" \
              "$(sed 's/\x1b\[[0-9;]*m//g' "$EQ3_BOOT_LOG" 2>/dev/null \
                  | tr -d '\r' | grep -a 'sta ip: ' \
                  | sed -n 's/.*sta ip: \([0-9.]*\).*/\1/p' | tail -1)"; do
    [ -n "$host" ] || continue
    case $seen in *" $host "*) continue ;; esac
    seen="$seen$host "
    printf '%s\n' "$host"
  done
}

# A GET on /eqiva/status is the cheapest proof that a candidate is the board:
# the answer is JSON and only this firmware serves that path.
eq3_probe() {
  curl -fsS --max-time "${1:-2}" "http://${2}/eqiva/status" 2>/dev/null |
    grep -q '"success"'
}

# Resolves and remembers the board address. EQ3_HOST is honoured exactly: if
# you typed an address, a different board must not be substituted behind your
# back. Only when nothing was specified does it use the cache, the address from
# the board's own boot log, and then one /24 scan, because the lease changes on
# every restart and a scan needs no typing.
eq3_host() {
  if [ -n "${EQ3_HOST:-}" ]; then
    if eq3_probe 3 "$EQ3_HOST"; then
      printf '%s\n' "$EQ3_HOST" >"$EQ3_HOST_FILE"
      printf '%s\n' "$EQ3_HOST"
      return 0
    fi
    echo "EQ3_HOST=$EQ3_HOST is not answering on /eqiva/status" >&2
    return 1
  fi

  local host
  while read -r host; do
    [ -n "$host" ] || continue
    if eq3_probe 2 "$host"; then
      printf '%s\n' "$host" >"$EQ3_HOST_FILE"
      printf '%s\n' "$host"
      return 0
    fi
  done < <(eq3_candidates)

  local prefix
  prefix=$(eq3_candidates | head -1 | sed -n 's/^\([0-9]*\.[0-9]*\.[0-9]*\.\).*/\1/p')
  [ -n "$prefix" ] || prefix=$(ipconfig getifaddr en0 2>/dev/null | sed -n 's/^\([0-9]*\.[0-9]*\.[0-9]*\.\).*/\1/p')
  [ -n "$prefix" ] || {
    echo "no board found: set EQ3_HOST=10.9.30.x or plug the board in and boot it" >&2
    return 1
  }
  echo "probing ${prefix}1-254 for the board..." >&2
  seq 1 254 | xargs -P 40 -I{} sh -c \
    "curl -fsS --max-time 1 'http://$prefix{}/eqiva/status' 2>/dev/null | grep -q '\"success\"' && echo $prefix{}" |
    head -1 | while read -r host; do
      printf '%s\n' "$host" >"$EQ3_HOST_FILE"
      printf '%s\n' "$host"
    done
}

# One line per command, always, so the bench has a record of what was asked and
# what the board said, even when the terminal was closed straight after.
eq3_record() {
  mkdir -p "$EQ3_LOG_DIR"
  printf '%s %s\n' "$(date '+%Y-%m-%dT%H:%M:%S%z')" "$*" >>"$EQ3_CALL_LOG"
}

# Archive every status snapshot: the timing and memory tables in BENCH.md are
# built out of this file, not out of what was on screen at the time.
eq3_archive() {
  mkdir -p "$EQ3_LOG_DIR"
  printf '{"at":"%s","host":"%s","status":%s}\n' "$(date '+%Y-%m-%dT%H:%M:%S%z')" "$1" "$2" >>"$EQ3_STATUS_LOG"
}

eq3_get_status() {
  curl -fsS --max-time 3 "http://$1/eqiva/status"
}

# Name the lock's own status code (eqiva enum) for one-off messages.
eq3_lock_name() {
  case ${1:-} in
    -1) echo none ;; 0) echo unknown ;; 1) echo moving ;;
    2) echo unlocked ;; 3) echo locked ;; 4) echo opened ;;
    *) echo "$1" ;;
  esac
}

# POST a JSON body and show the board's own answer. The endpoints answer with a
# JSON error message even on 4xx, and plain `curl -f` throws that away, which
# leaves "curl: (22) 400" as the only clue when the real reason is on the board.
eq3_post_json() {
  local host=$1 path=$2 json=$3 out http
  out=$(curl -sS --max-time 5 -X POST -H 'Content-Type: application/json' \
        --data-binary "$json" -w $'\n%{http_code}' "http://$host$path" 2>&1) || {
    echo "request to $path failed: $out" >&2
    return 1
  }
  http=${out##*$'\n'}
  out=${out%$'\n'*}
  if [ "${http:0:1}" != 2 ]; then
    echo "HTTP $http from $path: $(jq -r '.error // .message // "no message"' <<<"$out" 2>/dev/null || printf '%s' "$out")" >&2
    return 1
  fi
  printf '%s\n' "$out"
}

# Compact single-line form of a status snapshot, for watching while walking.
# Both state numbers are spelled out: verifiedState is HomeKit's (0 unlocked,
# 1 locked, 2 jammed, 3 unknown, 4/5 in motion, -1 never verified) and
# lastJob.lockStatus is what the lock itself reported (0 unknown, 1 moving,
# 2 unlocked, 3 locked, 4 opened, -1 nothing read). Those two enums differ, so
# printing bare numbers invites a wrong reading of a pass as a failure.
# Name the controller trigger for one-off messages.
eq3_trigger_name() {
  case ${1:-} in
    0) echo reconcile ;;
    1) echo status read ;;
    2) echo pairing ;;
    *) echo "unknown($1)" ;;
  esac
}

eq3_summary() {
  jq -r '
    def hk: {"-1":"never","0":"unlocked","1":"locked","2":"jammed","3":"unknown",
             "4":"unlocking","5":"locking"}[.|tostring] // (.|tostring);
    def eq: {"-1":"none","0":"unknown","1":"moving","2":"unlocked","3":"locked",
             "4":"opened"}[.|tostring] // (.|tostring);
    [
      "reg=\(.registered)", "conf=\(.credentialConfirmed)", "pend=\(.pendingPairing)",
      "state=\(.verifiedState|hk)", "addr=\(.address // "-")", "user=\(.userId // "-")",
      "stage=\(.lastJob.stage)", "err=\(.lastJob.error)", "lock=\(.lastJob.lockStatus|eq)",
      "cmd=\(.lastJob.commandSent // false)", "motion=\(.lastJob.motionSeen // false)",
      # The two figures that separate "the bolt was asked to move" from "a fresh read
      # said it was already there" - which `cmd=false` alone cannot tell apart.
      "wrote=\(if .lastJob.commandSent then "yes" else (if .lastJob.writeSkipped then "skipped" else "none" end) end)",
      "sends=\(.counters.commandsSent // "-")/skips=\(.counters.writesSkipped // "-")",
      "total=\(.lastJob.timingsMs.total)ms", "jobs=\(.counters.jobsRun)/\(.counters.jobsFailed)/\(.counters.jobsDropped)",
      # Internal RAM as a fraction of what the allocator was handed, the PSRAM that
      # the radio/TCP/crypto moves are supposed to land in, and the task closest to
      # overflowing its stack: the figures the stack sizes get argued from.
      "heap=\(.memory.internalFree)/\(.memory.internalLargestBlock) of \(.memory.internalTotal // "-")",
      "low=\(.memory.internalLowWater)", "stack=\(.memory.workerStackFreeBytes)",
      "psram=\(.memory.psramFree // "-")",
      "worst=\(.memory.taskStacks // [] | if length > 0 then "\(.[0].name):\(.[0].freeBytes)B" else "-" end)",
      # The three that separate "the lock would not answer" from "this board cannot"
      # ask: the latched state of the NimBLE host, the depth of the worker queue, and
      # how long it is since any session ran at all. No apostrophes in this filter:
      # the whole jq program is one single-quoted shell string.
      "host=\(if .bleHostUp then "up" else "DOWN" end)", "queue=\(.jobQueueBacklog // 0)",
      "age=\(.lastJobAgeMs // "-")ms",
      # A bootId that changes between two lines means the board restarted, and this
      # says why. Without it a restart looks identical to a hang plus a recovery.
      "boot=\(.bootId // "-")", "reset=\(.resetReason // "-")",
      # The lock being blind to its own bolt, named by the board: YES means every
      # actuation is unconfirmable until the bolt has travelled both directions. No
      # apostrophes inside this filter: the whole jq program is one quoted string.
      "calib=\(if .calibrationNeeded then "YES(\(.calibrationReason // "?"))" else "no" end)",
      "ble=\(.lastJob.bleRssi // "-")dBm", "wifi=\(.lastJob.wifiRssi // "-")dBm",
      "notify=\(.lastJob.notifyFragments // 0)", "cccd=\(.cccdMode // "-")",
      "auto=\(if .autoActuation then "ON" else "off" end)",
      (if .followUpInMs then "next=\(.followUpInMs)ms" else empty end),
      (if .inMotion then "moving" else empty end),
      (if .requestedTarget != null then "want=\(.requestedTarget|hk)" else empty end)
    ] | join(" ")' <<<"$1"
}

# Web-bundle digests, host side. The board hashes what it holds (`GET
# /eqiva/webassets`); these compute the same value over data/dist, and the two being
# equal is what "the board is current" means. Kept here because both ota-eq3.sh (to
# decide what to push) and webassets-eq3.sh (to report it) need them.
eq3_sha256_file() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1
  else shasum -a 256 "$1" | cut -d' ' -f1; fi
}

eq3_sha256_stdin() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum | cut -d' ' -f1
  else shasum -a 256 | cut -d' ' -f1; fi
}

# The bundle as the board sees it: /index.html.gz plus /assets/<file>, one per line
# as "<sha256>\t<path>", sorted by that path. This has to match
# WebServerManager::handleWebAssets exactly, or the two digests can never be equal
# and every run pushes everything - which is why the sort is byte-wise (`LC_ALL=C`),
# the way std::sort orders the board's list. Assumes the caller's cwd is the repo.
eq3_web_manifest() {
  {
    [ -f data/dist/index.html.gz ] &&
      printf '%s\t/index.html.gz\n' "$(eq3_sha256_file data/dist/index.html.gz)"
    for f in data/dist/assets/*; do
      [ -f "$f" ] || continue
      printf '%s\t/assets/%s\n' "$(eq3_sha256_file "$f")" "$(basename "$f")"
    done
  } | LC_ALL=C sort -t$'\t' -k2
}

eq3_web_digest() {
  eq3_web_manifest |
    while IFS=$'\t' read -r sum path; do printf '%s:%s\n' "$path" "$sum"; done |
    eq3_sha256_stdin
}

# `GET /eqiva/webassets` as JSON, or nothing when the board does not answer.
eq3_board_assets() {
  local host=$1; shift
  curl -sS --max-time 10 "http://$host/eqiva/webassets" ${AUTH[@]+"${AUTH[@]}"} 2>/dev/null || true
}
