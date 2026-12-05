#!/usr/bin/env bash
# Ask the EQIVA worker to do one thing, then watch until it reports an outcome.
#
#   act-eq3.sh s           status read only: no motion, safe
#   act-eq3.sh u           unlock   (the bolt will move)
#   act-eq3.sh l           lock     (the bolt will move)
#   act-eq3.sh -c skip s   run that job with the notify CCCD left alone
#   act-eq3.sh -c write s  run that job with a normal CCCD write (default)
#
# -c is a diagnostic switch, not a preference. Measured on a real lock: a GATT
# Write Request to the notify characteristic's CCCD is answered
# ATT_INSUFFICIENT_AUTHEN and the lock then drops the link with reason 0x20e
# (rejected for security reasons). "skip" is how we find out whether the lock
# notifies anyway. The mode stays set on the board until it is changed back.
#
# A queued lock/unlock has a boot-scoped request ID. Wait for its verdict;
# another request or a later poll is not evidence that this one succeeded.
#
# One request is one Bluetooth session. Inside the connection it already holds,
# the board reads where the bolt is and only writes COMMAND when that read says the
# bolt is not where it is being asked to go - so a request for a position the bolt
# already holds costs a read and makes no motor sound. That is a pass, not a
# failure, and `cmd=false` in the summary is what shows it.
#
# Reading before commanding used to be a session of its own, and that is why a
# single actuation job used to report twice. It no longer does: a second scan for a
# lock that stopped advertising because we had just been connected to it is how a
# good read was followed by `scan/peer-not-found`.
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/_eq3.sh"
eq3_need curl
eq3_need jq

cccd=${EQ3_CCCD:-}
what=''
# Options accepted anywhere: `-c` after the verb is the natural thing to type,
# and a silently ignored flag would mean the log says write while the run was a
# skip, or the other way round.
while [ $# -gt 0 ]; do
  case $1 in
    -c)
      [ $# -ge 2 ] || { echo "-c wants write or skip" >&2; exit 2; }
      cccd=$2
      shift 2
      ;;
    -h)
      sed -n '2,25p' "$0"
      exit 0
      ;;
    -*)
      echo "unknown option $1 (act-eq3.sh -h)" >&2
      exit 2
      ;;
    *)
      if [ -n "$what" ]; then
        echo "one of s|u|l expected, got a second word: $1" >&2
        exit 2
      fi
      what=$1
      shift
      ;;
  esac
done
if [ -n "$cccd" ] && [ "$cccd" != write ] && [ "$cccd" != skip ]; then
  echo "-c wants write or skip, got $cccd" >&2
  exit 2
fi
# 2 = Unlocked, 3 = Locked, 4 = Opened, 1 = Moving. An unlock also accepts 4: the
# lock's word for the door having been opened is not the word for an unlocked bolt,
# but a bolt that reported Opened after an unlock command is not locked, and calling
# that a failure would contradict what the bolt did. The board treats the two
# differently in the other direction - Opened never justifies *skipping* a command.
case $what in
  s | status) action=status; want='' ;;
  u | unlock) action=unlock; want="2 4" ;;
  l | lock) action=lock; want="3" ;;
  *)
    echo "usage: act-eq3.sh [-c write|skip] s|u|l   (s = status read, no motion)" >&2
    exit 2
    ;;
esac

host=$(eq3_host) || exit 1
before=$(eq3_get_status "$host") || {
  echo "board $host not answering" >&2
  rm -f "$EQ3_HOST_FILE"
  exit 1
}
runs=$(jq -r '.counters.jobsRun' <<<"$before")
registered=$(jq -r '.registered' <<<"$before")
pending=$(jq -r '.pendingPairing' <<<"$before")

if [ -n "$cccd" ]; then
  applied=$(eq3_post_json "$host" /eqiva/settings "{\"cccdMode\":\"$cccd\"}") || exit 1
  mode=$(jq -r '.cccdMode // "unknown"' <<<"$applied")
  echo "cccdMode=$mode"
fi

# A pending credential is a legitimate thing to act on: after power loss in the
# middle of a pairing, the next session is how the board proves the key it kept
# is the lock's, so `registered` alone would block the recovery path.
if [ "$registered" != true ] && [ "$pending" != true ]; then
  echo "no lock registered: run pair-eq3.sh first" >&2
  eq3_record "action=$action result=not-registered"
  exit 2
fi
if [ "$pending" = true ]; then
  echo "note: credential is still pending (pairing not confirmed); this job is the verification read"
fi

if [ "$action" != status ]; then
  echo ">> $action: the bolt will move. Stand where you can see or hear it."
fi
posted=$(eq3_post_json "$host" /eqiva/action "{\"action\":\"$action\"}") || {
  eq3_record "action=$action result=http-refused"
  exit 1
}
echo "queued: $(jq -r '.queued' <<<"$posted" 2>/dev/null || printf '%s' "$posted")"
if ! jq -e '.queued == true' >/dev/null <<<"$posted"; then
  eq3_record "action=$action result=refused"
  exit 1
fi
request=$(jq -r '.requestSeq // empty' <<<"$posted")
boot=$(jq -r '.bootId // empty' <<<"$posted")
eq3_record "action=$action host=$host cccd=${cccd:-unchanged} queued=$(jq -r '.queued' <<<"$posted" 2>/dev/null || echo '?')"

# A status read can legitimately take ~28 s: up to 15 s of scan passes when the
# lock is not advertising, plus a 12 s observation window. An actuation is longer
# again, and the length is the lock, not the code: the session (scan, connect,
# session init) plus the 5-15 s the bolt may take to start moving plus the travel
# plus a follow-up read. Give it room, or the bench reports TIMEOUT for a job that
# was still working.
deadline=$((SECONDS + ${EQ3_TIMEOUT:-$([ "$action" = status ] && echo 45 || echo 150)}))
want_trigger=$([ "$action" = status ] && echo 1 || echo 0)
json=$before
while [ $SECONDS -lt $deadline ]; do
  sleep 2
  json=$(eq3_get_status "$host") || continue
  eq3_archive "$host" "$json"
  printf '%s\n' "$(eq3_summary "$json")"
  if [ -n "$request" ]; then
    if [ "$(jq -r '.bootId' <<<"$json")" != "$boot" ]; then
      verdict=board-restarted
    elif [ "$(jq -r '.lastFinishedRequest' <<<"$json")" = "$request" ]; then
      verdict=$(jq -r '.lastRequestVerdict' <<<"$json")
    elif [ "$(jq -r '.requestSeq' <<<"$json")" = "$request" ]; then
      continue
    else
      verdict=result-no-longer-in-snapshot
    fi
    wrote=$(jq -r 'if .lastJob.commandSent then "COMMAND sent"
                   elif .lastJob.writeSkipped then "no COMMAND: a fresh read said the bolt was already there"
                   else "no COMMAND, for a reason the board did not name" end' <<<"$json")
    eq3_record "action=$action request=$request boot=$boot result=$verdict cmd=$(jq -r '.lastJob.commandSent // false' <<<"$json") write_skipped=$(jq -r '.lastJob.writeSkipped // false' <<<"$json")"
    if [ "$verdict" = verified ]; then
      echo "PASS request #$request verified by the lock ($wrote); verify physically"
      exit 0
    fi
    echo "FAIL request #$request: $verdict ($wrote)"
    exit 1
  fi
  # Status-only reads and older firmware have no actuation receipt.
  [ "$(jq -r '.counters.jobsRun' <<<"$json")" = "$runs" ] && continue

  # A verdict must come from the job we asked for: the board runs jobs of its own
  # (the boot read, the poll, the follow-up read after a mid-motion observation), so
  # a PASS taken from whatever lastJob happens to be current can describe someone
  # else's work. Trigger 0 is a reconcile, 1 a status read, 2 a pairing.
  trigger=$(jq -r '.lastJob.trigger // -1' <<<"$json")
  if [ "$trigger" != "$want_trigger" ]; then
    echo "   (job in progress is a $(eq3_trigger_name "$trigger"), not ours; still waiting)"
    continue
  fi

  stage=$(jq -r '.lastJob.stage' <<<"$json")
  error=$(jq -r '.lastJob.error' <<<"$json")
  status=$(jq -r '.lastJob.lockStatus' <<<"$json")
  if [ "$error" != ok ]; then
    # cmd/motion say which kind of failure this is, and they are the whole reason to
    # look: cmd=false means the board never asked (it read the bolt already there),
    # cmd=true motion=false means the lock was asked and never reported the bolt
    # travelling, cmd=true motion=true means it travelled and ended elsewhere.
    cmd=$(jq -r '.lastJob.commandSent // false' <<<"$json")
    motion=$(jq -r '.lastJob.motionSeen // false' <<<"$json")
    echo "FAIL job ran and failed: stage=$stage error=$error cmd=$cmd motion=$motion notify=$(jq -r '.lastJob.notifyFragments // 0' <<<"$json")"
    eq3_record "action=$action result=failed stage=$stage error=$error cmd=$cmd motion=$motion"
    exit 1
  fi
  if [ -n "$want" ]; then
    status_ok=yes
    case " $want " in
      *" $status "*) ;;
      *) status_ok=no ;;
    esac
    [ "$status_ok" = yes ] && {
      echo "PASS lock reports $(eq3_lock_name "$status") after $action; verify physically"
      eq3_record "action=$action result=pass status=$(eq3_lock_name "$status")"
      exit 0
    }
    # stage is "none" when the session finished cleanly (eqiva::stageName(Stage::None));
    # matching "done" here once made this branch dead and turned a wrong end position
    # into a bare TIMEOUT.
    [ "$status" != 1 ] && [ "$stage" = none ] && {
      echo "UNKNOWN command reached the lock but the reported status is $(eq3_lock_name "$status"), not one of: $(for w in $want; do eq3_lock_name "$w"; done | tr '\n' ' ')"
      eq3_record "action=$action result=state-mismatch status=$(eq3_lock_name "$status") cmd=$(jq -r '.lastJob.commandSent' <<<"$json") motion=$(jq -r '.lastJob.motionSeen' <<<"$json")"
      exit 1
    }
  else
    echo "PASS status read complete: lock reported $(eq3_lock_name "$status")"
    eq3_record "action=$action result=pass status=$(eq3_lock_name "$status")"
    exit 0
  fi
done

if [ "$(jq -r '.counters.jobsRun' <<<"$json")" = "$runs" ]; then
  echo "NO JOB RAN: the worker never started one. With no lock registered that is expected."
  eq3_record "action=$action result=no-job"
  exit 2
fi
echo "TIMEOUT: job started but no terminal status within the deadline; last stage=$(jq -r '.lastJob.stage' <<<"$json") cmd=$(jq -r '.lastJob.commandSent // false' <<<"$json") motion=$(jq -r '.lastJob.motionSeen // false' <<<"$json") lock=$(jq -r '.lastJob.lockStatus // -1' <<<"$json" | xargs eq3_lock_name)"
eq3_record "action=$action result=timeout cmd=$(jq -r '.lastJob.commandSent // false' <<<"$json") motion=$(jq -r '.lastJob.motionSeen // false' <<<"$json")"
exit 1
