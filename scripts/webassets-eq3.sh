#!/usr/bin/env bash
# Is the board's web partition the one this build produces - without pushing anything.
#
#   webassets-eq3.sh              digest of the board vs digest of data/dist
#   webassets-eq3.sh -v           also list every file, both sides
#   webassets-eq3.sh --host 10.9.30.x
#
# The board hashes what it holds (`GET /eqiva/webassets`, WebServerManager.cpp);
# this computes the same value over `data/dist` and compares. Equal means a web push
# would move zero bytes, and `ota-eq3.sh` makes that same comparison to decide what
# to send. Differs means the per-file push (`POST /ota/file?path=…`) sends only the
# files named here as differing.
#
# Exit status: 0 equal, 1 different, 2 no answer from the board. That makes it usable
# as a precondition in another script, which is how it gets used in BENCH runs.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
source "$(dirname "${BASH_SOURCE[0]}")/_eq3.sh"
eq3_need curl
eq3_need jq

verbose=0
while getopts "vh" opt; do
  case $opt in
    v) verbose=1 ;;
    h) sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) exit 2 ;;
  esac
done

host=$(eq3_host) || exit 1
AUTH=()
[ -n "${EQ3_USER:-}" ] && AUTH=(-u "$EQ3_USER:${EQ3_PASS:-}")

board_json=$(eq3_board_assets "$host")
board_digest=$(jq -r '.digest // ""' <<<"$board_json" 2>/dev/null || printf '')
if [ -z "$board_digest" ]; then
  echo "no digest from http://$host/eqiva/webassets - a board that predates this endpoint, or web auth is on and EQ3_USER/EQ3_PASS are not set" >&2
  [ -n "$board_json" ] && printf '%s\n' "$board_json" | head -3 >&2
  eq3_record "webassets host=$host result=no-answer"
  exit 2
fi

build_digest=$(eq3_web_digest)
build_files=$(eq3_web_manifest | wc -l | tr -d ' ')
build_bytes=$(eq3_web_manifest | while IFS=$'\t' read -r _ p; do wc -c < "data/dist$p"; done | awk '{t+=$1} END {print t+0}')

printf 'board  %s  %s files, %s B\n' "$board_digest" \
  "$(jq -r '.files' <<<"$board_json")" "$(jq -r '.bytes' <<<"$board_json")"
printf 'build  %s  %s files, %s B\n' "$build_digest" "$build_files" "$build_bytes"

if [ "$board_digest" = "$build_digest" ]; then
  echo "same: a web push would move nothing"
  eq3_record "webassets host=$host result=same digest=$board_digest"
  exit 0
fi

echo "different:"
# Per file: what the board has, what the build has, and the three ways they disagree.
# Deliberately a `|` delimiter, not a tab: `IFS=$'\t' read` collapses consecutive tabs
# (tab is IFS whitespace), so a file missing from one side gets the other side's
# digest read into the wrong variable - measured, then fixed. join compares bytes, not
# locales, hence LC_ALL=C, matching eq3_web_manifest and std::sort on the board.
LC_ALL=C join -t'|' -a1 -a2 -o '0,1.1,2.1' -j 2 \
  <(jq -r '.assets[]? | [.sha256, .path] | join("|")' <<<"$board_json" | LC_ALL=C sort -t'|' -k2) \
  <(eq3_web_manifest | tr '\t' '|' | LC_ALL=C sort -t'|' -k2) |
  while IFS='|' read -r path board_sum build_sum; do
    case "$board_sum:$build_sum" in
      ":")             echo "  ??    $path" ;;
      ":$build_sum")   echo "  send  $path  (not on the board)" ;;
      "$board_sum:")   echo "  extra $path  (on the board, not in this build; harmless, the page names its chunks)" ;;
      "$board_sum:$board_sum") [ "$verbose" = 1 ] && echo "  ok    $path" ;;
      *)               echo "  send  $path  (bytes differ)" ;;
    esac
  done

eq3_record "webassets host=$host result=differ board=$board_digest build=$build_digest"
exit 1
