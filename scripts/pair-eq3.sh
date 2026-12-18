#!/usr/bin/env bash
# Register an EQIVA Key Card against the lock in front of you, then watch the
# BLE worker until it reports a verdict.
#
#   pair-eq3.sh                 read the Key Card from the clipboard (pbpaste)
#   pair-eq3.sh 'M1234567890ABK…'   pass it directly
#   pair-eq3.sh -f card.txt     read it from a file
#   pair-eq3.sh -y              send without the confirmation enter
#   pair-eq3.sh -C              confirm re-registration (takes another lock user slot)
#   pair-eq3.sh -c skip         set the CCCD experiment first (see act-eq3.sh)
#
# The Key Card is the whole payload from the eQ-3 app / QR code:
# M<12 hex address>K<32 hex card key><optional 10 char serial>. Separators are
# ignored by the board. A bare 32-hex card key is refused on purpose: without
# the address the board cannot know which lock it is registering.
#
# Nothing here needs much typing on purpose - the payload comes from the
# clipboard and the only keystroke before the request is Enter.
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/_eq3.sh"
eq3_need curl
eq3_need jq
command -v pbpaste >/dev/null 2>&1 || true

card=''
card_file=''
assume_yes=0
confirm_reregister=0
cccd=${EQ3_CCCD:-}
# Hand-written rather than getopts on purpose: getopts stops at the first
# non-option, so `pair-eq3.sh PAYLOAD -c skip` silently ignored -c and ran in the
# default mode while the log looked like a skip run. Options are accepted
# anywhere, and an unrecognised dash-word is an error, not a card.
while [ $# -gt 0 ]; do
  case $1 in
    -f)
      [ $# -ge 2 ] || { echo "-f wants a file name" >&2; exit 2; }
      card_file=$2
      shift 2
      ;;
    -y)
      assume_yes=1
      shift
      ;;
    -C)
      confirm_reregister=1
      shift
      ;;
    -c)
      [ $# -ge 2 ] || { echo "-c wants write or skip" >&2; exit 2; }
      cccd=$2
      shift 2
      ;;
    -h)
      sed -n '2,20p' "$0"
      exit 0
      ;;
    -*)
      echo "unknown option $1 (pair-eq3.sh -h)" >&2
      exit 2
      ;;
    *)
      if [ -n "$card" ]; then
        echo "two Key Card payloads given; using the first" >&2
      else
        card=$1
      fi
      shift
      ;;
  esac
done
if [ -n "$cccd" ] && [ "$cccd" != write ] && [ "$cccd" != skip ]; then
  echo "-c wants write or skip, got $cccd" >&2
  exit 2
fi

if [ -z "$card" ] && [ -n "$card_file" ]; then
  card=$(cat "$card_file")
fi
if [ -z "$card" ] && command -v pbpaste >/dev/null 2>&1; then
  card=$(pbpaste || true)
fi
card=${card//$'\r'/}
card=${card//$'\n'/}
if [ -z "$card" ]; then
  echo "no Key Card: copy the payload from the eQ-3 app, then run pair-eq3.sh" >&2
  echo "(or pair-eq3.sh 'M...K...' / pair-eq3.sh -f card.txt)" >&2
  exit 2
fi

# Same split the firmware does: 'M' + 12 hex address + 'K' + exactly 32 hex
# card key + an optional 10 character serial from [0-9A-Z]. The serial is not
# hex - real eQ-3 payloads start it with "NEQ" - so the 32-hex field boundary
# is fixed by position, and the regex follows the firmware rather than guessing.
flat=$(printf '%s' "$card" | tr -d '[:space:]-_.:' | tr '[:lower:]' '[:upper:]')
if [[ $flat =~ ^M[0-9A-F]{12}K[0-9A-F]{32}[0-9A-Z]{10}$ ]]; then
  echo "parsed: address=${flat:1:12}  card key=${flat:14:32}  serial=${flat:46:10}"
elif [[ $flat =~ ^M[0-9A-F]{12}K[0-9A-F]{32}$ ]]; then
  echo "parsed: address=${flat:1:12}  card key=${flat:14:32}  serial=-"
elif [[ $flat =~ ^[0-9A-F]{32}$ ]]; then
  echo "that is a bare card key with no lock address; the board will refuse it." >&2
  echo "use the full payload from the QR code: M<12 hex>K<32 hex><serial>" >&2
  exit 2
else
  echo "does not look like a Key Card payload (want M<12 hex>K<32 hex>[serial])" >&2
  echo "first characters: ${flat:0:12}…  length=${#flat}" >&2
  exit 2
fi

host=$(eq3_host) || exit 1
before=$(eq3_get_status "$host") || {
  echo "board $host not answering" >&2
  rm -f "$EQ3_HOST_FILE"
  exit 1
}
runsBefore=$(jq -r '.counters.jobsRun' <<<"$before")
echo "board $host  registered=$(jq -r '.registered' <<<"$before")  pending=$(jq -r '.pendingPairing' <<<"$before")  cccd=$(jq -r '.cccdMode // "-"' <<<"$before")  jobs_done=$runsBefore"
if [ -n "$cccd" ]; then
  applied=$(eq3_post_json "$host" /eqiva/settings "{\"cccdMode\":\"$cccd\"}") || exit 1
  echo "cccdMode=$(jq -r '.cccdMode // "?"' <<<"$applied")"
fi

echo
echo "Put the lock in pairing mode: hold its open button about 5 s until it signals."
if [ "$assume_yes" != 1 ]; then
  read -r -p "Then press Enter to send the registration (Ctrl-C to abandon): " _
fi

# The endpoint parses the body as JSON (cJSON), not as a form: a form-encoded
# --data-urlencode is rejected with 400 "Failed to parse JSON body", and that
# looks like a card problem when it is only a content problem. jq builds the
# body, so a payload with odd characters still arrives intact.
body=$(jq -Rn --arg card "$card" --arg name "${EQ3_USER:-ESP_HOMEKIT}" \
  '{card:$card,name:$name}')
if [ "$confirm_reregister" = 1 ]; then
  body=$(jq -c '. + {confirm:true}' <<<"$body")
fi
posted=$(eq3_post_json "$host" /eqiva/pair "$body") || {
  echo "FAIL the board refused the request before queuing (message above)" >&2
  eq3_record "pair result=http-refused payload=${flat:1:12}"
  exit 1
}
queued=$(jq -r '.queued' <<<"$posted" 2>/dev/null || printf '%s' "$posted")
echo "queued: $queued"
eq3_record "pair host=$host queued=$queued addr=${flat:1:12} serial=${flat:46:10}"
[ "$queued" = true ] || {
  echo "FAIL the board refused the payload before queuing (see its console log)" >&2
  exit 1
}

deadline=$((SECONDS + ${EQ3_TIMEOUT:-180}))
attempted=-1
while [ $SECONDS -lt $deadline ]; do
  sleep 2
  json=$(eq3_get_status "$host") || continue
  eq3_archive "$host" "$json"

  # lastJob is only replaced when a job finishes, so a board that queued our
  # request and is still working shows the previous attempt's stage/error.
  # Deciding from that snapshot blamed the previous failure on this attempt and
  # then advised a forget. Wait until the job counter passes the value read
  # before the POST: from then on the stage and error are this attempt's.
  runs=$(jq -r '.counters.jobsRun' <<<"$json")
  if [ "$runs" -le "$runsBefore" ]; then
    if [ "$(jq -r '.pendingPairing' <<<"$json")" = true ] && [ "$attempted" != "$((runsBefore + 1))" ]; then
      attempted=$((runsBefore + 1))
      printf '     attempt %s queued, waiting for it to finish (up to %ss)\n' "$attempted" "${EQ3_TIMEOUT:-180}"
    fi
    continue
  fi
  if [ "$attempted" != "$runs" ]; then
    attempted="$runs"
    stage=$(jq -r '.lastJob.stage' <<<"$json")
    if [ "$stage" = none ]; then
      # The record is staged before the job starts, so pending plus a stale
      # counter is the in-progress case; anything else needs the fresh result.
      continue
    fi
  fi
  printf '%s\n' "$(eq3_summary "$json")"
  if [ "$(jq -r '.credentialConfirmed' <<<"$json")" = true ]; then
    echo "PASS credential confirmed: user=$(jq -r '.userId' <<<"$json") total=$(jq -r '.lastJob.timingsMs.total' <<<"$json")ms"
    echo "     check the eQ-3 app for a new user named ${EQ3_USER:-ESP_HOMEKIT}"
    eq3_record "pair result=confirmed"
    exit 0
  fi
  error=$(jq -r '.lastJob.error' <<<"$json")
  stage=$(jq -r '.lastJob.stage' <<<"$json")
  if [ "$error" != ok ]; then
    # A job that failed before the command stage has its pending record
    # discarded by the worker, and the error is published a few milliseconds
    # before that discard, so one extra read decides which outcome this is
    # instead of guessing from a snapshot caught in between.
    sleep 1
    json=$(eq3_get_status "$host") || continue
    eq3_archive "$host" "$json"
    pending=$(jq -r '.pendingPairing' <<<"$json")

    if [ "$pending" != true ]; then
      echo "FAIL registration failed at stage=$stage error=$error"
      echo "     nothing was stored and no user slot was taken on the lock"
      echo "     put the lock back in pairing mode (hold open ~5 s) and run this again"
      eq3_record "pair result=failed stage=$stage error=$error"
      exit 1
    fi
    if [ "$stage" = command ]; then
      # The only case where the credential is deliberately kept: the request
      # reached the lock, so the slot may be taken and a retry would burn a
      # second one. A status read with the pending key is what proves it.
      echo "UNKNOWN the request reached the lock's command stage; the credential is kept pending." >&2
      echo "     do not pair again: that would take a second user slot." >&2
      echo "     run: ./scripts/act-eq3.sh s" >&2
      eq3_record "pair result=unknown stage=$stage error=$error"
      exit 1
    fi
    echo "UNKNOWN job failed at stage=$stage error=$error and a pending record is still stored." >&2
    echo "     clear it on purpose before trying again:" >&2
    echo "     curl -s -X POST -H 'Content-Type: application/json' -d '{\"confirm\":true}' http://$host/eqiva/forget" >&2
    eq3_record "pair result=stale-pending stage=$stage error=$error"
    exit 1
  fi
done

echo "TIMEOUT no verdict within ${EQ3_TIMEOUT:-180}s; last state above. Do not re-pair: read status first."
eq3_record "pair result=timeout"
exit 1
