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
# A request is only queued by the endpoint; the real result is the next
# /eqiva/status snapshot, so this script records the job counters first and
# waits for a new job to land. Reading "success": true from the POST alone
# would only prove the queue accepted it.
#
# The reconcile rule is worth seeing here: if the lock already reports the
# requested state the worker reads and issues no command, so there is no motor
# sound. That is a pass, not a failure.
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
case $what in
  s | status) action=status; want=-1 ;;
  u | unlock) action=unlock; want=2 ;;   # 2 = Unlocked, 3 = Locked, 1 = Moving
  l | lock) action=lock; want=3 ;;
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
eq3_record "action=$action host=$host cccd=${cccd:-unchanged} queued=$(jq -r '.queued' <<<"$posted" 2>/dev/null || echo '?')"

# A status read can now legitimately take ~28 s: up to 15 s of scan passes when
# the lock is not advertising, plus a 12 s observation window. Give it room, or
# the bench reports TIMEOUT for a job that was still working.
deadline=$((SECONDS + ${EQ3_TIMEOUT:-$([ "$action" = status ] && echo 45 || echo 90)}))
want_trigger=$([ "$action" = status ] && echo 1 || echo 0)
json=$before
while [ $SECONDS -lt $deadline ]; do
  sleep 2
  json=$(eq3_get_status "$host") || continue
  eq3_archive "$host" "$json"
  printf '%s\n' "$(eq3_summary "$json")"
  [ "$(jq -r '.counters.jobsRun' <<<"$json")" = "$runs" ] && continue

  # A verdict must come from the job we asked for. The board runs jobs of its own
  # (the boot read, the poll, a mid-motion follow-up), and a single actuation job
  # reports twice - the read, then the command - so a PASS taken from whatever
  # lastJob happens to be current can describe someone else's work. Trigger 0 is a
  # reconcile, 1 a status read, 2 a pairing.
  trigger=$(jq -r '.lastJob.trigger // -1' <<<"$json")
  if [ "$trigger" != "$want_trigger" ]; then
    echo "   (job in progress is a $(eq3_trigger_name "$trigger"), not ours; still waiting)"
    continue
  fi

  stage=$(jq -r '.lastJob.stage' <<<"$json")
  error=$(jq -r '.lastJob.error' <<<"$json")
  status=$(jq -r '.lastJob.lockStatus' <<<"$json")
  if [ "$error" != ok ]; then
    echo "FAIL job ran and failed: stage=$stage error=$error notify=$(jq -r '.lastJob.notifyFragments // 0' <<<"$json")"
    eq3_record "action=$action result=failed stage=$stage error=$error"
    exit 1
  fi
  if [ "$want" -ge 0 ]; then
    [ "$status" = "$want" ] && {
      echo "PASS lock reports $(eq3_lock_name "$status") after $action; verify physically"
      eq3_record "action=$action result=pass status=$(eq3_lock_name "$status")"
      exit 0
    }
    [ "$status" != 1 ] && [ "$stage" = done ] && {
      echo "UNKNOWN command reached the lock but the reported status is $(eq3_lock_name "$status"), not $(eq3_lock_name "$want")"
      eq3_record "action=$action result=state-mismatch status=$(eq3_lock_name "$status")"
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
echo "TIMEOUT: job started but no terminal status within the deadline; last stage=$(jq -r '.lastJob.stage' <<<"$json")"
eq3_record "action=$action result=timeout"
exit 1
