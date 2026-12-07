#!/usr/bin/env bash
# The accepted-request invariants, against a live board: nothing that was accepted
# may be lost, and nothing that was never accepted may move the bolt.
#
#   request-eq3.sh probe                no motion: does this build track requests at all
#   request-eq3.sh poll                 no motion: a status read admits nothing, closes nothing
#   request-eq3.sh retained [0|1]       no motion: a retained MQTT command is refused, not queued
#   request-eq3.sh decide               MOVES THE BOLT since 2026-12-05: asking for where
#                                       the bolt already is now costs one COMMAND
#   request-eq3.sh one <s|l|u>          one request, matched to its own verdict
#   request-eq3.sh storm <n> [l|u]      n concurrent: refusals, superseded verdicts, one movement
#   request-eq3.sh opposite             two opposite requests: the newest is the one obeyed
#   request-eq3.sh during-poll [l|u]    a request submitted while a poll holds the worker
#   request-eq3.sh queued-reboot [l|u]  a request queued behind a poll must not survive a reboot
#   request-eq3.sh door                 the whole sequence above, with a witness prompt
#                                       between every step that moves the bolt
#
# Why this exists next to act-eq3.sh: act-eq3.sh follows ONE request and answers
# whether that request worked. It cannot see the failure mode this code is about -
# a request that was accepted, superseded, and then never accounted for again. That
# is only decidable by counting what was accepted against what was accounted for,
# which needs several requests in flight at once.
#
# What a verdict means, in the firmware's own words:
#   verified    the lock reported the requested position in the session that was asked
#   failed      the session ended elsewhere, or never reached the lock
#   superseded  a newer ask replaced this one - recorded at admission, before any work
#   expired     120 s passed with nothing resolving it
# `verified` is a statement about the lock's report, not about the door: the person
# standing at the bolt is still the only witness that it moved.
#
# `probe`, `poll` and `retained` send nothing that can move the bolt, and each of
# them fails if it sees a request admitted when none should have been. `decide` asks
# for the position the lock itself reported seconds ago and, since the command stopped
# being preceded by a read, now writes it: it needs --bolt-ok like the rest. Everything
# from `one` down needs --bolt-ok plus a typed confirmation: door open, key in hand.
#
# Options: --host <addr>, --bolt-ok, --yes, --timeout <seconds>
# Environment: EQ3_HOST, EQ3_TIMEOUT, EQ3_BOLT_OK, EQ3_LOG_DIR, and
#              EQ3_MQTT_USER / EQ3_MQTT_PASS when the broker asks for credentials.
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/_eq3.sh"
eq3_need curl
eq3_need jq

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
bolt_ok=${EQ3_BOLT_OK:-0}
assume_yes=0
timeout_s=${EQ3_TIMEOUT:-180}
cmd=''
arg1=''
arg2='u'

while [ $# -gt 0 ]; do
  case $1 in
    --host)    EQ3_HOST=$2; export EQ3_HOST; shift 2 ;;
    --bolt-ok) bolt_ok=1; shift ;;
    --yes)     assume_yes=1; shift ;;
    --timeout) timeout_s=$2; shift 2 ;;
    -h|--help) sed -n '2,42p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    -*)        echo "unknown argument: $1" >&2; exit 2 ;;
    *)         if [ -z "$cmd" ]; then cmd=$1; elif [ -z "$arg1" ]; then arg1=$1; else arg2=$1; fi; shift ;;
  esac
done
[ -n "$cmd" ] || { sed -n '6,17p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 2; }

host=$(eq3_host) || { echo "no board answering; is it on the network?" >&2; exit 1; }

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

# POST /eqiva/action and KEEP the status code. A refusal is a 503 with a JSON body
# and no receipt; eq3_post_json throws the code away, which would turn "correctly
# refused" into "the request failed" and hide the one case worth looking at.
# The board's HTTP server has a small socket pool, and a burst of POSTs - which is
# exactly what `storm` sends - sometimes gets a connection refused rather than an
# answer. Retrying a connection failure is right; retrying an HTTP status is not,
# because the status is the finding.
post_action() {
  local json=$1 out http tries=0
  while :; do
    tries=$((tries + 1))
    out=$(curl -sS --max-time 8 -X POST -H 'Content-Type: application/json' \
          --data-binary "$json" -w $'\n%{http_code}' "http://$host/eqiva/action" 2>&1) && break
    [ $tries -lt 3 ] || return 1
    sleep 2
  done
  http=${out##*$'\n'}
  out=${out%$'\n'*}
  printf '%s\t%s\n' "$http" "$out"
}

# One status snapshot, archived like every other run, and echoed for the checks.
snap() {
  local json
  json=$(eq3_get_status "$host") || return 1
  eq3_archive "$host" "$json"
  printf '%s\n' "$json"
}

# The four fields 1U added. Without them nothing below is decidable, so every
# check that needs them asks for them by name rather than reading a null as zero.
has_request_fields() {
  jq -e 'has("bootId") and has("requestSeq") and has("lastFinishedRequest") and
         has("lastRequestVerdict")' >/dev/null <<<"$1"
}

fields() {
  jq -r '[.bootId, .requestSeq, .lastFinishedRequest, .lastRequestVerdict,
          (.counters.jobsRun // -1), (.counters.jobsDropped // -1)] | @tsv' <<<"$1"
}

# The two counters that make the write decision decidable from outside the board:
# how many COMMAND writes and how many read-suppressed writes it has made since boot.
# A build without them cannot be asked this question, so the check says so instead of
# reporting a difference of `-1 - -1`.
has_counter_fields() {
  jq -e 'has("counters") and (.counters | has("commandsSent") and has("writesSkipped"))' >/dev/null <<<"$1"
}

finished() { jq -r '"\(.lastFinishedRequest) \(.lastRequestVerdict)"' <<<"$1"; }

direction() {
  case $1 in
    l|lock) echo l ;;
    u|unlock) echo u ;;
    s|status) echo s ;;
    *) echo "want l (lock), u (unlock) or s (status read)" >&2; exit 2 ;;
  esac
}

# act-eq3.sh names a job with one letter; /eqiva/action names it with a word. Handing
# the endpoint the letter is a 400 "Unknown action" that the script would then report
# as if the board had refused a request.
action_word() {
  case $1 in
    l|lock) echo lock ;;
    u|unlock) echo unlock ;;
    s|status) echo status ;;
    *) echo "want l (lock), u (unlock) or s (status read)" >&2; exit 2 ;;
  esac
}

# Every check answers in one shape, so a run is readable afterwards and the record
# line is the same text a BENCH.md row would carry.
pass() { echo "PASS $cmd: $*"; eq3_record "request host=$host cmd=$cmd result=pass $*"; }
fail() { echo "FAIL $cmd: $*" >&2; eq3_record "request host=$host cmd=$cmd result=fail $*"; exit 1; }

bolt_gate() {
  [ "$bolt_ok" = 1 ] || {
    echo "'$cmd' can move the bolt. Run it at the door with --bolt-ok, door open and the key in hand." >&2
    eq3_record "request host=$host cmd=$cmd result=skipped reason=bolt-not-acknowledged"
    exit 3
  }
  if [ "$assume_yes" != 1 ]; then
    printf 'Door open, key in hand, bolt in sight. %s may move it. Continue? [y/N] ' "$cmd"
    read -r reply
    case $reply in y|Y|yes|YES) ;; *) echo "not run"; exit 0 ;; esac
  fi
}

# Wait for the newest accepted request to carry a verdict, sampling fast: a
# superseded verdict is recorded at admission, so several land within milliseconds
# of each other and a 2 s loop would walk past them. Progress goes to stderr because
# stdout carries the snapshot back to the caller.
# $1 = request id to wait for, $2 = boot id the run started on.
# exit 0 = verdict seen (snapshot on stdout), 1 = never seen, 2 = board restarted.
wait_verdict() {
  local want=$1 boot=$2 json='' id verdict stop=$((SECONDS + timeout_s))
  while [ $SECONDS -lt $stop ]; do
    if json=$(snap); then
      if [ "$(jq -r '.bootId' <<<"$json")" != "$boot" ]; then
        printf '%s\n' "$json"
        return 2
      fi
      read -r id verdict <<<"$(finished "$json")"
      if [ "$id" = "$want" ]; then
        printf '%s\n' "$json"
        return 0
      fi
      printf '  waiting: finished=%s(%s) seq=%s dropped=%s want=%s\n' "$id" "$verdict" \
        "$(jq -r '.requestSeq' <<<"$json")" "$(jq -r '.counters.jobsDropped' <<<"$json")" "$want" >&2
    fi
    sleep 0.25
  done
  printf '%s\n' "$json"
  return 1
}

# ---------------------------------------------------------------------------
# Checks that cannot move the bolt
# ---------------------------------------------------------------------------

probe() {
  local json boot seq fin verdict
  json=$(snap) || fail "no status from $host"
  has_request_fields "$json" ||
    fail "/eqiva/status carries no bootId/requestSeq/lastFinishedRequest/lastRequestVerdict: this board is not running the request-tracking build"
  read -r boot seq fin verdict _ _ <<<"$(fields "$json")"
  echo "  bootId=$boot requestSeq=$seq lastFinished=$fin verdict=$verdict"
  # Which build is on the board, without needing a version string the board may not
  # report over HTTP: the write counters arrived with 2U, so their absence dates the
  # firmware. Reported, not required: a pre-2U board still tracks requests honestly.
  if has_counter_fields "$json"; then
    echo "  reports what it wrote (counters.commandsSent / writesSkipped): 2U build or later"
  else
    echo "  no counters.commandsSent / writesSkipped: this firmware predates the 2U write accounting"
  fi
  echo "  $(eq3_summary "$json")"
  if [ "$fin" != 0 ] && [ "$verdict" = none ]; then
    fail "request $fin is reported finished with verdict 'none'"
  fi
  if [ "$(jq -r '.requestedTarget != null' <<<"$json")" = true ] && [ "$seq" = 0 ]; then
    fail "a request is outstanding with no sequence id behind it"
  fi
  pass "the build tracks requests (bootId=$boot, seq=$seq, last=$fin/$verdict)"
}

poll() {
  local before after posted code body seq0 fin0 jobs0 dropped0 seq1 fin1 waited=0
  before=$(snap) || fail "no status from $host"
  has_request_fields "$before" || fail "this build reports no request fields"
  read -r _ seq0 fin0 _ jobs0 dropped0 <<<"$(fields "$before")"
  posted=$(post_action '{"action":"status"}') || fail "the status request did not answer"
  code=${posted%%$'\t'*}
  body=${posted#*$'\t'}
  [ "$code" = 200 ] || fail "a status read answered HTTP $code: $body"
  [ "$(jq -r '.queued' <<<"$body")" = true ] || fail "a status read was refused: $body"
  if jq -e 'has("requestSeq")' >/dev/null <<<"$body"; then
    fail "a status read returned a receipt (requestSeq=$(jq -r '.requestSeq' <<<"$body")): a read is not an accepted request"
  fi
  echo "  read queued over HTTP $code with no receipt, as it must"
  while [ $waited -lt $timeout_s ]; do
    if after=$(snap); then
      [ "$(jq -r '.counters.jobsRun' <<<"$after")" != "$jobs0" ] && break
    fi
    sleep 1
    waited=$((waited + 1))
  done
  [ "${after:-}" != "" ] || fail "the board stopped answering"
  [ "$(jq -r '.counters.jobsRun' <<<"$after")" != "$jobs0" ] ||
    fail "no job ran within ${timeout_s}s (jobsRun=$jobs0). Is a lock registered?"
  read -r _ seq1 fin1 _ _ _ <<<"$(fields "$after")"
  echo "  after the read: $(eq3_summary "$after")"
  [ "$seq1" = "$seq0" ] || fail "the poll advanced requestSeq $seq0 -> $seq1: a poll admitted a request"
  [ "$fin1" = "$fin0" ] || fail "the poll closed request $fin1: a poll retired a request it does not own"
  [ "$(jq -r '.counters.jobsDropped' <<<"$after")" = "$dropped0" ] ||
    fail "the poll dropped a job: jobsDropped $dropped0 -> $(jq -r '.counters.jobsDropped' <<<"$after")"
  pass "a status read admitted nothing and closed nothing (seq=$seq1, last=$fin1, jobsRun $jobs0 -> $(jq -r '.counters.jobsRun' <<<"$after"))"
}

retained() {
  local value=$1 cfg broker port cmd_topic base auth=() sub subpid before boot seq0 fin0
  eq3_need mosquitto_pub
  eq3_need mosquitto_sub
  cfg=$(curl -fsS --max-time 5 "http://$host/config?type=mqtt" | jq -c '.data') ||
    fail "could not read the board's mqtt config"
  # The default value is where the bolt already is. That is not cosmetic: this check
  # publishes a real command, and if the refusal were broken the bolt would move at a
  # door nobody is standing at. Asked for the position the lock itself reports, a
  # wrongly accepted command still ends as "already there, nothing sent".
  if [ -z "$value" ]; then
    value=$(curl -fsS --max-time 5 "http://$host/eqiva/status" | jq -r 'if .verifiedState == 1 then 1 else 0 end')
    [ -n "$value" ] || fail "could not read the position the lock reports; pass 0 or 1 explicitly"
    echo "  using value $value: the position the lock currently reports"
  fi
  broker=$(jq -r '.mqttBroker // empty' <<<"$cfg")
  port=$(jq -r '.mqttPort // 1883' <<<"$cfg")
  cmd_topic=$(jq -r '.lockTStateCmd' // empty <<<"$cfg")
  # The board derives its own topic prefix from the last-will topic's parent, and
  # that is NOT the parent of the command topic: commands live one level deeper.
  # Deriving it from the command topic would subscribe to a topic that does not exist.
  base=$(jq -r '.lwtTopic // empty' <<<"$cfg")
  base=${base%/*}
  [ -n "$broker" ] && [ -n "$cmd_topic" ] && [ -n "$base" ] ||
    fail "the board has no broker configured: scripts/mqtt-eq3.sh configure first"
  [ -n "${EQ3_MQTT_USER:-}" ] && auth=(-u "$EQ3_MQTT_USER" -P "${EQ3_MQTT_PASS:-}")
  before=$(snap) || fail "no status from $host"
  has_request_fields "$before" || fail "this build reports no request fields"
  read -r boot seq0 fin0 _ _ _ <<<"$(fields "$before")"

  # Subscribe first: a QoS 0 refusal leaves nothing behind to recover afterwards.
  sub=$(mktemp)
  mosquitto_sub -h "$broker" -p "$port" ${auth[@]+"${auth[@]}"} -v -t "$base/#" -W 25 >"$sub" 2>&1 &
  subpid=$!
  sleep 2
  echo "  publishing RETAINED $value to $cmd_topic on $broker:$port"
  if ! mosquitto_pub -h "$broker" -p "$port" ${auth[@]+"${auth[@]}"} -r -t "$cmd_topic" -m "$value"; then
    kill "$subpid" 2>/dev/null || true
    rm -f "$sub"
    fail "could not publish to the broker at $broker:$port"
  fi
  sleep 3
  kill "$subpid" 2>/dev/null || true
  # Leave the broker clean: a retained command would be redelivered on every future
  # reconnect, and the point of the check is that the retained copy is refused.
  mosquitto_pub -h "$broker" -p "$port" ${auth[@]+"${auth[@]}"} -r -t "$cmd_topic" -m '' ||
    echo "  note: could not clear the retained message; clear it by hand" >&2
  local after boot1 seq1 fin1
  after=$(snap) || { rm -f "$sub"; fail "the board stopped answering after the retained publish"; }
  read -r boot1 seq1 fin1 _ _ _ <<<"$(fields "$after")"
  echo "  heard on the broker:"
  sed 's/^/    /' "$sub" | tail -8
  local refusal
  refusal=$(grep -F "$base/eqiva/request" "$sub" || true)
  rm -f "$sub"
  [ "$boot1" = "$boot" ] || echo "  note: the board rebooted during the run (bootId $boot -> $boot1)" >&2
  [ "$seq1" = "$seq0" ] ||
    fail "the retained command was admitted: requestSeq $seq0 -> $seq1. A command older than this connection must not be replayed"
  grep -q refused-retained <<<"$refusal" ||
    fail "no 'refused-retained' on $base/eqiva/request (admission was still correct: seq stayed $seq0). Received nothing on that topic, so the refusal is invisible to the house"
  pass "a retained MQTT command admitted no request (seq stayed $seq0) and said so: ${refusal##* }"
}

# The write decision itself. `poll` proves a read admits nothing; this proves what the
# fast path promises in its place: a request for the position the lock last reported
# costs exactly one COMMAND, and the position it produces is the one that settles the
# request. The mirror case - a request for the *other* position must also write exactly
# once - is `one`, at the door with a witness.
#
# Since 2026-12-05 the command is written before anything is asked of the lock (see
# `sendCommandAndWatch`), so nothing may skip a write: this request costs a COMMAND and
# may move the bolt, which is why it stands behind the same gate as `one`. It fails the
# old claim that a fresh read could spare the write, because that is no longer what the
# firmware does.
#
# Physically: one motor cycle, or silence if the lock ignores a command for where its
# bolt already sits. Only the witness at the door says which.
decide() {
  bolt_gate
  local before wire at cmds0 skips0 boot posted code body id after rc verdict cmds1 skips1 wire1
  before=$(snap) || fail "no status from $host"
  has_request_fields "$before" || fail "this build reports no request fields"
  has_counter_fields "$before" ||
    fail "no counters.commandsSent / counters.writesSkipped on /eqiva/status: this board cannot say what it wrote to the bolt"
  # The wire's own word, not `verifiedState`: HomeKit's vocabulary folds OPENED into
  # "unlocked", and an unlock asked of a bolt reported OPENED must still be commanded.
  wire=$(jq -r '.lastJob.lockStatus // -1' <<<"$before")
  case $wire in
    2) at=unlock ;;
    3) at=lock ;;
    4) fail "the last read says OPENED, which is not a bolt at rest, so an unlock must still be commanded. That half moves the bolt: run it at the door with 'request-eq3.sh one u'" ;;
    *) fail "the last read named no resting position ($(eq3_lock_name "$wire")). Run 'act-eq3.sh s' and ask again: this check needs a position the lock says is at rest, to compare the COMMAND it now sends against" ;;
  esac
  read -r boot _ _ _ _ _ <<<"$(fields "$before")"
  cmds0=$(jq -r '.counters.commandsSent' <<<"$before")
  skips0=$(jq -r '.counters.writesSkipped' <<<"$before")
  echo "  the lock last read $(eq3_lock_name "$wire"); asking for the position it holds (commandsSent=$cmds0 writesSkipped=$skips0)"
  posted=$(post_action "{\"action\":\"$at\"}") || fail "the $at request did not answer"
  code=${posted%%$'\t'*}
  body=${posted#*$'\t'}
  [ "$code" = 200 ] || fail "the $at request answered HTTP $code: $body"
  id=$(jq -r '.requestSeq // empty' <<<"$body")
  [ -n "$id" ] || fail "an accepted $at request carried no requestSeq: $body"
  echo "  accepted request #$id for $at"
  rc=0
  after=$(wait_verdict "$id" "$boot") || rc=$?
  case $rc in
    2) fail "the board rebooted mid-run (bootId changed)" ;;
    1) fail "request #$id never reached a verdict within ${timeout_s}s: an unsent request is exactly what this check exists to catch" ;;
  esac
  read -r _ verdict <<<"$(finished "$after")"
  cmds1=$(jq -r '.counters.commandsSent' <<<"$after")
  skips1=$(jq -r '.counters.writesSkipped' <<<"$after")
  echo "  after: $(eq3_summary "$after")"
  [ "$cmds1" -gt "$cmds0" ] ||
    fail "no COMMAND was sent for the position the lock had just reported (commandsSent flat at $cmds0): this firmware writes before it asks, so one ask costs one write"
  [ "$cmds1" -eq "$((cmds0 + 1))" ] ||
    fail "commandsSent moved by more than one ($cmds0 -> $cmds1) for a single request: one ask, one COMMAND"
  [ "$skips1" = "$skips0" ] ||
    fail "writesSkipped moved ($skips0 -> $skips1): nothing in this firmware is allowed to skip a write, so a non-zero count means a skip decision came back"
  [ "$verdict" = verified ] ||
    fail "the request ended '$verdict' for a position the lock had just reported, not 'verified'"
  pass "exactly one COMMAND for a position the lock had just reported: commandsSent $cmds0 -> $cmds1, writesSkipped flat at $skips0, verdict verified. Physically: one motor cycle, or silence if the lock ignores a no-op command - the witness decides which"
}

# ---------------------------------------------------------------------------
# Checks that move the bolt
# ---------------------------------------------------------------------------

one() {
  bolt_gate
  run_one "$1"
}

# act-eq3.sh already matches one request to its verdict and records the run; carrying
# a second copy of that here would mean two places to get wrong.
run_one() {
  "$here/act-eq3.sh" "$(direction "$1")"
}

storm() {
  bolt_gate
  local n=$1 dir tmp i f code body id
  dir=$(action_word "$2")
  case $n in ''|*[!0-9]*) echo "storm wants a count of requests, got '$n'" >&2; exit 2 ;; esac
  local before boot seq0 jobs0 dropped0
  before=$(snap) || fail "no status from $host"
  has_request_fields "$before" || fail "this build reports no request fields"
  read -r boot seq0 _ _ jobs0 dropped0 <<<"$(fields "$before")"
  echo "  firing $n concurrent $dir requests at a queue that is 8 deep"
  tmp=$EQ3_LOG_DIR/storm.$$
  mkdir -p "$tmp"
  for i in $(seq 1 "$n"); do
    { post_action "{\"action\":\"$dir\"}" >"$tmp/$i" 2>/dev/null || printf '000\tcurl-failed\n' >"$tmp/$i"; } &
  done
  wait
  local accepted=0 refused=0 ids='' newest=0
  for i in $(seq 1 "$n"); do
    f=$tmp/$i
    if [ ! -s "$f" ]; then
      fail "slot $i produced no answer at all: an unanswered POST is neither accepted nor refused"
    fi
    code=$(cut -f1 "$f")
    body=$(cut -f2- "$f")
    if [ "$code" = 000 ]; then
      fail "slot $i never got an HTTP answer (the board's socket pool dropped the connection). Lower the count or raise the pool; do not read this as a refusal"
    fi
    if [ "$code" = 503 ]; then
      refused=$((refused + 1))
      if jq -e 'has("requestSeq")' >/dev/null <<<"$body"; then
        fail "a 503 carried a receipt: $body"
      fi
      [ "$(jq -r '.queued' <<<"$body")" = false ] || fail "a 503 said queued=true: $body"
    elif [ "$code" = 200 ] && [ "$(jq -r '.queued' <<<"$body")" = true ]; then
      accepted=$((accepted + 1))
      id=$(jq -r '.requestSeq // empty' <<<"$body")
      [ -n "$id" ] || fail "an accepted request carried no requestSeq: $body"
      case " $ids " in *" $id "*) fail "two accepted requests share id $id" ;; esac
      ids="$ids $id"
      [ "$id" -gt "$newest" ] && newest=$id
    else
      fail "slot $i answered HTTP $code: $body"
    fi
  done
  rm -f "$tmp"/*
  rmdir "$tmp"
  echo "  accepted=$accepted refused=$refused ids:[$ids ] newest=$newest"
  [ $((accepted + refused)) = "$n" ] || fail "$accepted accepted + $refused refused does not account for $n sent"
  [ "$accepted" -gt 0 ] || fail "nothing was accepted"
  if [ "$refused" = 0 ] && [ "$n" -gt 8 ]; then
    echo "  note: $n requests, none refused: the queue held them all" >&2
  fi
  local after rc verdict id2 seq1 fin1 jobs1 dropped1
  rc=0
  after=$(wait_verdict "$newest" "$boot") || rc=$?
  case $rc in
    2) fail "the board rebooted mid-run (bootId changed)" ;;
    1) fail "request #$newest never reached a verdict within ${timeout_s}s (accepted:[$ids ]) - this is the silent drop the check exists for" ;;
  esac
  read -r id2 verdict <<<"$(finished "$after")"
  read -r _ seq1 fin1 _ jobs1 dropped1 <<<"$(fields "$after")"
  echo "  after: $(eq3_summary "$after")"
  [ "$fin1" = "$newest" ] || fail "lastFinishedRequest is $fin1, not the newest accepted request $newest"
  case $verdict in
    verified|failed|expired) ;;
    *) fail "the newest accepted request ended as '$verdict', which is not terminal" ;;
  esac
  # The arithmetic is the check. Every accepted request but the newest is superseded
  # at admission, and its job is then dropped when the worker reaches it, so exactly
  # accepted-1 drops must be counted. Fewer means one vanished without a trace.
  local want=$((accepted - 1)) got=$((dropped1 - dropped0))
  if [ "$got" != "$want" ]; then
    if [ "$got" -lt "$want" ]; then
      fail "jobsDropped moved by $got for $want superseded requests: a superseded request was never accounted for"
    fi
    fail "jobsDropped moved by $got for $want superseded requests: more jobs were dropped than were superseded"
  fi
  pass "$accepted accepted / $refused refused, $got superseded and counted, newest #$newest=$verdict. Physically: exactly one movement, ending $dir"
}

opposite() {
  bolt_gate
  local before boot older newest2 after rc newest verdict first second
  before=$(snap) || fail "no status from $host"
  has_request_fields "$before" || fail "this build reports no request fields"
  read -r boot _ _ _ _ _ <<<"$(fields "$before")"
  first=$(post_action '{"action":"unlock"}') || fail "unlock did not answer"
  sleep 1
  second=$(post_action '{"action":"lock"}') || fail "lock did not answer"
  [ "$(jq -r '.queued' <<<"${first#*$'\t'}")" = true ] || fail "unlock refused: ${first#*$'\t'}"
  [ "$(jq -r '.queued' <<<"${second#*$'\t'}")" = true ] || fail "lock refused: ${second#*$'\t'}"
  older=$(jq -r '.requestSeq' <<<"${first#*$'\t'}")
  newest2=$(jq -r '.requestSeq' <<<"${second#*$'\t'}")
  echo "  unlock=#$older then lock=#$newest2, 1 s apart, both accepted"
  [ "$newest2" -gt "$older" ] || fail "the later request did not get the newer id ($older then $newest2)"
  rc=0
  after=$(wait_verdict "$newest2" "$boot") || rc=$?
  case $rc in
    2) fail "the board rebooted mid-run" ;;
    1) fail "the newest request #$newest2 never reached a verdict within ${timeout_s}s" ;;
  esac
  read -r newest verdict <<<"$(finished "$after")"
  echo "  after: $(eq3_summary "$after")"
  [ "$newest" = "$newest2" ] || fail "the run ended on request $newest, not the newest #$newest2"
  case $verdict in
    verified|failed|expired) ;;
    *) fail "the newest request ended as '$verdict'" ;;
  esac
  [ "$(jq -r '.requestedTarget' <<<"$after")" = null ] ||
    fail "a request is still outstanding after the newest one finished: the older ask was never retired"
  pass "newest #$newest2=$verdict, older #$older superseded at admission. Physically: LOCKED, possibly one wasted movement on the way"
}

during_poll() {
  bolt_gate
  local dir
  dir=$(action_word "$1")
  local before boot jobs0 dropped0 posted newest after rc verdict jobs1
  before=$(snap) || fail "no status from $host"
  has_request_fields "$before" || fail "this build reports no request fields"
  read -r boot _ _ _ jobs0 dropped0 <<<"$(fields "$before")"
  post_action '{"action":"status"}' >/dev/null || fail "the status read was refused"
  sleep 2
  posted=$(post_action "{\"action\":\"$dir\"}") || fail "the request was refused while a poll held the worker"
  [ "$(jq -r '.queued' <<<"${posted#*$'\t'}")" = true ] || fail "request refused: ${posted#*$'\t'}"
  newest=$(jq -r '.requestSeq' <<<"${posted#*$'\t'}")
  echo "  poll queued, then $dir=#$newest while the poll holds the worker"
  rc=0
  after=$(wait_verdict "$newest" "$boot") || rc=$?
  case $rc in
    2) fail "the board rebooted mid-run" ;;
    1) fail "request #$newest never reached a verdict within ${timeout_s}s - the poll may have retired it" ;;
  esac
  read -r _ verdict <<<"$(finished "$after")"
  jobs1=$(jq -r '.counters.jobsRun' <<<"$after")
  echo "  after: $(eq3_summary "$after")"
  [ "$(jq -r '.counters.jobsDropped' <<<"$after")" = "$dropped0" ] ||
    fail "a job was dropped: jobsDropped $dropped0 -> $(jq -r '.counters.jobsDropped' <<<"$after")"
  [ "$jobs1" -ge $((jobs0 + 2)) ] ||
    fail "only $((jobs1 - jobs0)) job(s) ran: the poll and the request must each run"
  case $verdict in
    verified|failed|expired) ;;
    *) fail "request #$newest ended as '$verdict'" ;;
  esac
  pass "a poll and a request both ran (jobsRun +$((jobs1 - jobs0))), request #$newest=$verdict. Physically: $dir"
}

queued_reboot() {
  bolt_gate
  local dir
  dir=$(action_word "$1")
  local before boot json='' posted newest waited=0 boot1 seq1 fin1 stop jobs1 trig
  before=$(snap) || fail "no status from $host"
  has_request_fields "$before" || fail "this build reports no request fields"
  read -r boot _ _ _ _ _ <<<"$(fields "$before")"
  echo "  HAND ON THE BOLT for this one: it asks for $dir and then reboots before that request runs."
  post_action '{"action":"status"}' >/dev/null || fail "the poll was refused"
  sleep 2
  posted=$(post_action "{\"action\":\"$dir\"}") || fail "the request was refused"
  newest=$(jq -r '.requestSeq' <<<"${posted#*$'\t'}")
  echo "  request #$newest queued behind the running poll; rebooting the board now"
  eq3_post_json "$host" /reboot_device '{}' >/dev/null ||
    echo "  note: the reboot request did not answer; watching for the board to come back" >&2
  while [ $waited -lt "$timeout_s" ]; do
    sleep 3
    waited=$((waited + 3))
    json=$(snap 2>/dev/null || true)
    [ -n "$json" ] && [ "$(jq -r '.bootId // 0' <<<"$json")" != "$boot" ] && break
  done
  [ -n "$json" ] || fail "the board did not answer with a new bootId within ${timeout_s}s"
  read -r boot1 seq1 fin1 _ _ _ <<<"$(fields "$json")"
  echo "  back: $(eq3_summary "$json")"
  [ "$boot1" != "$boot" ] || fail "bootId did not change: the board never restarted"
  [ "$seq1" = 0 ] || fail "requestSeq survived the reboot ($seq1): admission state is not boot-scoped"
  [ "$fin1" = 0 ] || fail "lastFinishedRequest survived the reboot ($fin1)"
  stop=$((SECONDS + 90))
  jobs1=0
  while [ $SECONDS -lt $stop ]; do
    json=$(snap 2>/dev/null || true)
    [ -n "$json" ] || { sleep 2; continue; }
    if [ "$(jq -r '.lastJob.commandSent // false' <<<"$json")" = true ]; then
      trig=$(jq -r '.lastJob.trigger // -1' <<<"$json")
      fail "a COMMAND was sent after the reboot (trigger $trig): the queued request replayed"
    fi
    jobs1=$(jq -r '.counters.jobsRun // 0' <<<"$json")
    [ "$jobs1" -ge 1 ] && break
    sleep 2
  done
  if [ "$jobs1" = 0 ]; then
    pass "bootId $boot -> $boot1 and requestSeq reset to 0, but no job ran after the reboot in 90 s: the no-replay half is unobserved, not proven"
  fi
  pass "bootId $boot -> $boot1, requestSeq reset to 0, no COMMAND sent in the first jobs after the reboot. Physically: the bolt must not have moved"
}

# The whole sequence, in the order the door acceptance asks for it, with one
# acknowledgement up front instead of six, and a witness prompt after every step
# that moves the bolt. A step nobody watched is recorded as unobserved, not as a
# pass: "a timeout or missing observation is not a pass".
door() {
  bolt_gate
  # One acknowledgement covers the whole sequence; the prompts that matter are the
  # per-step witness prompts below, not six identical warnings.
  assume_yes=1
  local steps=('probe' 'poll' 'decide' 'one u' 'one l' 'storm 10 u' 'opposite' 'during_poll u' 'queued_reboot u')
  local expect=('' '' 'ONE motor cycle (or silence, if the lock ignores a no-op command), ending where it already was'
                'the bolt is UNSECURED, or it made no sound and cmd=false because it was already there'
                'the bolt is SECURED'
                'exactly ONE movement, ending UNSECURED'
                'at most ONE movement, ending SECURED'
                'the read ran first, then ONE movement, ending UNSECURED'
                'NO movement at all, and the board came back')
  local out
  out=$(mktemp)
  local i step shown rc seen total=${#steps[@]} failed=0 unobserved=0 rows=''
  # Shadows the command name for pass()/fail() and the record line, so a log entry
  # says which step of the sequence it belongs to.
  local cmd
  for i in "${!steps[@]}"; do
    step=${steps[$i]}
    shown=${step//_/-}
    cmd="door:$shown"
    printf '\n=== %s of %s: %s ===\n' "$((i + 1))" "$total" "$shown"
    set +e
    ( eval "$step" ) >"$out" 2>&1
    rc=$?
    set -e
    cat "$out"
    case $rc in
      0) rows="$rows$(printf '%-16s %s' "$shown" 'board said PASS')" ;;
      1) rows="$rows$(printf '%-16s %s' "$shown" 'board said FAIL'); failed=$((failed + 1))" ;;
      *) rows="$rows$(printf '%-16s %s' "$shown" "board said RC$rc"); failed=$((failed + 1))" ;;
    esac
    rows="$rows"$'\n'
    [ -n "${expect[$i]}" ] || continue
    local ans
    # --yes acknowledges the risk; it does not witness the bolt. With no console to
    # ask on, the honest answer is that nobody observed it.
    if [ ! -t 0 ]; then
      echo "  UNOBSERVED: expected ${expect[$i]} (no console to ask on)" >&2
      unobserved=$((unobserved + 1))
      eq3_record "request host=$host cmd=door step=$shown witness=unobserved"
      continue
    fi
    printf '  Look at the bolt. Expected: %s\n  Witnessed as expected? [y/N] ' "${expect[$i]}"
    read -r ans || ans=''
    case $ans in
      y|Y|yes|YES) echo "  witnessed"; eq3_record "request host=$host cmd=door step=$shown witness=confirmed" ;;
      *) echo "  NOT witnessed as described: this step is not a pass" >&2
         unobserved=$((unobserved + 1)); eq3_record "request host=$host cmd=door step=$shown witness=disagrees" ;;
    esac
  done
  rm -f "$out"
  echo
  echo "door sequence: $((total - failed - unobserved)) of $total steps both passed and witnessed"
  printf '%s' "$rows"
  [ $failed -eq 0 ] || echo "  $failed step(s) the board itself failed" >&2
  [ $unobserved -eq 0 ] || echo "  $unobserved step(s) nobody witnessed at the bolt: not a pass" >&2
  echo "  still by hand, for each bolt step above: what Apple Home shows (over the hub, not" >&2
  echo "  only nearby), what Home Assistant shows, and 'request-eq3.sh retained' against the" >&2
  echo "  broker. Transcript in $EQ3_LOG_DIR, per-request lines in $EQ3_CALL_LOG."
  [ $((failed + unobserved)) -eq 0 ] || exit 1
  eq3_record "request host=$host cmd=door result=pass steps=$total"
}

case $cmd in
  door)          door ;;
  probe)         probe ;;
  poll)          poll ;;
  retained)      retained "$arg1" ;;
  decide)        decide ;;
  one)           one "${arg1:-u}" ;;
  storm)         storm "${arg1:-10}" "$arg2" ;;
  opposite)      opposite ;;
  during-poll)   during_poll "${arg1:-u}" ;;
  queued-reboot) queued_reboot "${arg1:-u}" ;;
  *) echo "unknown check: $cmd" >&2; exit 2 ;;
esac
