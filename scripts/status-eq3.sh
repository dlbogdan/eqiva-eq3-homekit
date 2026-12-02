#!/usr/bin/env bash
# One-glance view of the EQIVA lock path: what is registered, what the last BLE
# session did, and how much memory is left.
#
#   status-eq3.sh            one snapshot
#   status-eq3.sh -w         keep watching, 3 s apart, until Ctrl-C
#   status-eq3.sh -w -n 20   watch 20 snapshots
#   status-eq3.sh -r         raw JSON
#
# Every snapshot is appended to /tmp/eqiva/eq3_status.jsonl; the timing and
# memory tables in docs/eqiva/BENCH.md are built from that file.
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/_eq3.sh"
eq3_need curl
eq3_need jq

watch=0
rounds=1
raw=0
while getopts "wn:rh" opt; do
  case $opt in
    w) watch=1 ;;
    n) rounds=$OPTARG ;;
    r) raw=1 ;;
    h) sed -n '2,12p' "$0"; exit 0 ;;
    *) exit 2 ;;
  esac
done

host=$(eq3_host) || exit 1
[ "$watch" = 1 ] && rounds=${rounds:-0}

i=0
while :; do
  i=$((i + 1))
  if ! json=$(eq3_get_status "$host"); then
    echo "board $host not answering; it may have rebooted or changed lease" >&2
    rm -f "$EQ3_HOST_FILE"
    eq3_record "status host=$host result=http-failed"
    exit 1
  fi
  eq3_archive "$host" "$json"
  if [ "$raw" = 1 ]; then
    printf '%s\n' "$json"
  else
    printf '%2d  %s\n' "$i" "$(eq3_summary "$json")"
  fi
  [ "$watch" = 1 ] || break
  [ "$rounds" -gt 0 ] && [ "$i" -ge "$rounds" ] && break
  sleep 3
done

eq3_record "status host=$host result=ok $(jq -r '"stage=\(.lastJob.stage) err=\(.lastJob.error) reg=\(.registered)"' <<<"$json")"
