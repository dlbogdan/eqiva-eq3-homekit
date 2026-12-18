#!/usr/bin/env bash
# Update the board over the network: build, cold-verify, push, reboot, confirm.
#
#   ./scripts/ota-eq3.sh                  # build, verify, push web + app, reboot, confirm
#   ./scripts/ota-eq3.sh --dry            # everything up to the push, nothing sent
#   ./scripts/ota-eq3.sh --no-build       # push what is already built (still cold-verified)
#   ./scripts/ota-eq3.sh --app-only       # push the app image only
#   ./scripts/ota-eq3.sh --web-only       # push the web image only
#   ./scripts/ota-eq3.sh --full-web       # rewrite the whole web partition instead of the changed files
#   ./scripts/ota-eq3.sh --host 10.9.30.x # name the board instead of finding it
#   ./scripts/ota-eq3.sh --target pros3   # other bench board
#   ./scripts/ota-eq3.sh --yes            # no confirmation prompt
#   ./scripts/ota-eq3.sh --allow-same-version
#
# Environment: EQ3_HOST, EQ3_USER/EQ3_PASS (only needed when the board has web
# auth switched on; the endpoint answers unauthenticated when it is off),
# EQ3_OTA_TIMEOUT (seconds to wait for the board back, default 180),
# EQ3_IDF_EXPORT, EQ3_LOG_DIR.
#
# What makes this different from `curl --data-binary @bin`:
#
#   1. The artifacts are the ones the cable path would write. The build is the full
#      `idf.py build` (the `app` target does not regenerate the littlefs image), and
#      the same cold verification `flash-eq3.sh` runs happens before anything is
#      sent - so the "app and web must travel together" trap that script exists for
#      is closed here too.
#   2. Both halves go up in one run, both with skipReboot, and only then does the
#      board restart. Web first, then app: an interrupted *app* push leaves the
#      board running its old build with a new UI on disk, which is recoverable by
#      pushing the app again. App first would leave a new image about to boot over a
#      web partition that had just been erased.
#   3. Afterwards the board is asked who it is, twice over: the firmware version and
#      the OTA slot it is now running (over the WebSocket - no GET carries the
#      version), and the asset names it is actually serving for the UI (plain HTTP,
#      compared against what the build produced). "Update Complete" from the board
#      only means the bytes were written.
#   4. A version that has not moved is refused. The version is stamped by the
#      root CMakeLists.txt - eqiva-eq3-homekit-<short sha>, plus -dirty when the
#      tree has changes - and always fits the 31 characters the image descriptor
#      holds, so it names the commit the image was built from and moves with
#      every commit. (Historical note, measured on the live board 2026-12-04:
#      before that the version was the nearest git tag truncated to 31
#      characters, so commits since a tag did not move it, uncommitted work was
#      invisible from the network, and two tags sharing a 31-character prefix
#      could not be told apart.)
#   5. Nothing is sent that the partition cannot hold. Sizes are read from the table
#      the build resolved, and the margin is not symmetric: the app has 37 % of its
#      slot free, the web image is 917,504 bytes in a partition of exactly
#      917,504 bytes, and only 165,901 of those bytes are content - which is why the
#      default web push is per-file (`/ota/file`) and not the whole image.
#
# Deliberately NOT done: nothing here touches the lock. No BLE command, no
# actuation request. And a warning the first run has to answer - no over-the-air
# update has ever been performed on these boards; every recorded update in
# docs/eqiva/BUILD_RECORD.md is a cable flash.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$here/_eq3.sh"
source "$here/_eq3_idf.sh"

TARGET=tinys3
MODE=both
BUILD_IT=1
DRY=0
ASSUME_YES=0
ALLOW_SAME_VERSION=0
FULL_WEB=0

while [ $# -gt 0 ]; do
  case $1 in
    --target)            TARGET=$2; shift 2 ;;
    --host)              EQ3_HOST=$2; export EQ3_HOST; shift 2 ;;
    --app-only)          MODE=app; shift ;;
    --web-only)          MODE=web; shift ;;
    --no-build)          BUILD_IT=0; shift ;;
    --dry)               DRY=1; shift ;;
    --yes)               ASSUME_YES=1; shift ;;
    --allow-same-version) ALLOW_SAME_VERSION=1; shift ;;
    --full-web)          FULL_WEB=1; shift ;;
    -h|--help)           sed -n '2,/^set -euo/p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//; $d'; exit 0 ;;
    *)                   echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

BUILD=build-$TARGET
SDKCONFIG=sdkconfig.$TARGET
[ -f "$SDKCONFIG" ] || { echo "no $SDKCONFIG for target $TARGET" >&2; exit 1; }
APP_BIN=$BUILD/HomeKey-ESP32.bin
WEB_BIN=$BUILD/spiffs.bin

eq3_need curl
eq3_need jq
WS_RUN=''
for candidate in node bun; do
  command -v "$candidate" >/dev/null 2>&1 && { WS_RUN=$candidate; break; }
done
[ -n "$WS_RUN" ] || echo "note: no node or bun, so the firmware version and OTA slot cannot be read from the board; the update will be checked only by what it serves" >&2

# ---------------------------------------------------------------
# Who is out there, and what is it running?
# ---------------------------------------------------------------
host=$(eq3_host) || exit 1
before=$(eq3_get_status "$host") || { echo "board $host not answering" >&2; exit 1; }
eq3_archive "$host" "$before"
echo "board $host"
echo "  lock:  $(eq3_summary "$before")"

version_now=''
slot_now=''
slot_next=''
if [ -n "$WS_RUN" ]; then
  ws=$("$WS_RUN" "$here/eq3_ws.mjs" "$host" sysinfo ota_info 2>/dev/null || true)
  version_now=$(printf '%s\n' "$ws" | jq -r 'select(.type=="sysinfo") | .version' 2>/dev/null | head -1)
  slot_now=$(printf '%s\n' "$ws" | jq -r 'select(.type=="ota_info") | .running_partition' 2>/dev/null | head -1)
  slot_next=$(printf '%s\n' "$ws" | jq -r 'select(.type=="ota_info") | .next_update_partition' 2>/dev/null | head -1)
fi
if [ -n "$version_now" ]; then
  echo "  runs:  version=$version_now slot=${slot_now:-?} next slot=${slot_next:-?}"
else
  echo "  runs:  version unknown (no WebSocket answer)"
fi

# ---------------------------------------------------------------
# Build, then cold-verify exactly what the cable path would write.
# ---------------------------------------------------------------
if [ "$BUILD_IT" = 1 ]; then
  eq3_idf_env || exit 1
  eq3_build "$BUILD" "$SDKCONFIG" "$EQ3_LOG_DIR/${TARGET}_ota_build.log" || {
    echo "build failed, nothing sent" >&2
    exit 1
  }
fi
[ -f "$APP_BIN" ] || { echo "no $APP_BIN: build first (drop --no-build)" >&2; exit 1; }
if [ "$MODE" != app ]; then
  [ -f "$WEB_BIN" ] || { echo "no $WEB_BIN: the full build is what produces it" >&2; exit 1; }
fi

echo "verifying the artifacts offline (the same checks flash-eq3.sh runs)"
./scripts/flash-eq3.sh --verify --target "$TARGET" || {
  echo "verification failed, nothing sent" >&2
  exit 1
}

# The version stamped into the image we are about to push.
desc=$(eq3_app_desc "$APP_BIN") || exit 1
IFS=$'\t' read -r version_new build_time app_name image_sha <<<"$desc"
echo "  built: version=$version_new app=$app_name built=$build_time idf-sha=${image_sha:0:16}"

# Refuse to write an image bigger than the partition it goes into. Sizes are read
# out of the build's own output, not guessed in the script: the bench targets use
# different partition tables (tinys3 has 3 MB app slots and a 1.8 MB web partition,
# so a full-size web image is *almost* exactly its partition), and the board only
# refuses an oversized image after the bytes have been sent. build-<target>/config/
# sdkconfig.json carries the table this build actually resolved, relative to the
# project root; the CSV's own offset column gives each partition's size.
files=()
[ "$MODE" != web ] && files+=("$APP_BIN")
[ "$MODE" != app ] && files+=("$WEB_BIN")
table=$(sed -n 's/.*"PARTITION_TABLE_CUSTOM_FILENAME": * "\(.*\)".*/\1/p' \
        "$BUILD/config/sdkconfig.json" 2>/dev/null | head -1)
[ -n "$table" ] && [ -f "$table" ] || table=$(sed -n \
        's/^CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="\(.*\)"$/\1/p' "$SDKCONFIG" 2>/dev/null | head -1)
if [ -n "$table" ] && [ -f "$table" ]; then
  echo "  table: $table"
  for f in "${files[@]}"; do
    [ -f "$f" ] || continue
    case $f in "$APP_BIN") what=app ;; *) what=spiffs ;; esac
    limit=$(eq3_partition_size "$table" "$what")
    size=$(wc -c <"$f" | tr -d ' ')
    if [ -n "$limit" ]; then
      if [ "$size" -gt "$limit" ]; then
        echo "$f is $size bytes and its partition holds $limit: refusing" >&2
        exit 1
      fi
      echo "  size:  $(basename "$f") $size of $limit bytes ($(( (limit - size) * 100 / limit )) % free)"
    else
      echo "  size:  $(basename "$f") $size bytes, no partition found for it in $table" >&2
    fi
  done
else
  echo "note: cannot tell which partition table $BUILD used; the board itself refuses an oversized image" >&2
fi

# The version stamped into the image: eqiva-eq3-homekit-<short sha>[-dirty], set
# by the root CMakeLists.txt at configure time. It fits the descriptor's 31
# characters by construction (25 clean, 31 dirty), so nothing is truncated and
# the string names the commit. `git describe` is kept only as local context for
# the refusal below.
describe=$(git describe --tags 2>/dev/null || echo unknown)

if [ -n "$version_now" ] && [ "$version_now" = "$version_new" ] && [ "$ALLOW_SAME_VERSION" != 1 ] && [ "$MODE" != web ]; then
  echo "refusing: the board already reports version $version_new." >&2
  echo "  That version names the commit the image was built from (git describe, local:" >&2
  echo "  $describe). An equal version means an equal build - with one exception: two" >&2
  echo "  different dirty trees of the same commit share one -dirty string. Pass" >&2
  echo "  --allow-same-version if that is what you meant." >&2
  eq3_record "ota host=$host result=refused reason=same-version version=$version_new"
  exit 1
fi

if [ "$DRY" = 1 ]; then
  echo "--dry: built and verified, nothing sent"
  eq3_record "ota host=$host result=dry version=$version_new built=$build_time"
  exit 0
fi

if [ "$ASSUME_YES" != 1 ]; then
  if [ "$MODE" != app ] && [ "$FULL_WEB" = 1 ]; then
    echo "note: --full-web erases the whole web partition before the body is written" \
      "(WebServerManager.cpp, the /ota/littlefs route), and that partition is exactly the" \
      "size of the image. A push that dies partway leaves no web UI: GET / answers 404 while" \
      "the JSON API keeps working. Confirmed on 2026-12-04, and confirmed recoverable - the" \
      "next push wrote the image and the UI came back." >&2
  elif [ "$MODE" != app ]; then
    echo "note: the web half is compared by SHA-256 first (GET /eqiva/webassets); only the" \
      "files that differ are sent, one at a time, each written to <path>.part and renamed." \
      "The partition is never erased, so an interrupted push costs one file, not the UI." >&2
  fi
  printf 'Push to %s: %s%s, rebooting the board. The lock is not touched. Continue? [y/N] ' \
    "$host" "$(basename "$APP_BIN")" "$([ "$MODE" = app ] || printf ' + %s' "$(basename "$WEB_BIN")")"
  read -r reply || reply=''
  case $reply in y|Y|yes|YES) ;; *) echo "not sent"; exit 0 ;; esac
fi

AUTH=()
[ -n "${EQ3_USER:-}" ] && AUTH=(-u "$EQ3_USER:${EQ3_PASS:-}")

# One upload: the board answers when the last byte has been written, so this blocks
# for as long as the image takes. Plain HTTP, like every other eq3 script: with
# webHttpsEnabled on the board listens on 443 and none of these tools find it.
#
# `-H 'Expect:'` is not cosmetic, it is the fix for the first live failure
# (2026-12-04): curl sends `Expect: 100-continue` for bodies over 1 KB, this board
# never answers with 100, and after --expect100-timeout the push dies 5 s in with
# `408 Request Timeout / Server closed this connection` - esp-httpd's own answer to a
# header read that timed out (httpd_parse.c:526, httpd_txrx.c:473), so the request was
# never even parsed. Measured on the same board, same file, one minute apart:
#   with the header  http=408 t=5.07 s  up=131,072 B
#   without it       http=200 t=8.43 s  up=1,975,968 B
# A rejected push of that kind is harmless: nothing is erased before the request is
# parsed, which is why the web partition survived it.
#
# The retry loop is for the second live failure, which was not a protocol problem at
# all. The server runs max_open_sockets = 4 with lru_purge_enable on
# (WebServerManager.cpp:286-290), and it keeps WebSocket clients in that pool; a
# client whose close is not handled cleanly stays. Three probe runs of this script in
# two minutes, and the board was reporting "Removed WebSocket client fd=56, remaining:
# 2" while an upload died at 5,592 of 1,835,008 bytes with `httpd_sock_err: error in
# recv : 104` (peer reset) followed by its own `{"error":"Receive error"}`. The board
# reaps a connection to make room, and the connection it reaps can be the upload. So:
# retry, and wait between attempts for the pool to empty. Retrying is safe by design -
# a half-received littlefs body leaves a broken web partition (confirmed: GET / went
# to 404 until the next push landed, in 4.7 s), and a half-received app image is
# aborted with esp_ota_abort and never becomes the boot target.
push() {
  local what=$1 file=$2 url="http://$host/ota/$1?skipReboot=true" out http
  local size tries attempt
  size=$(wc -c <"$file" | tr -d ' ')
  tries=${EQ3_PUSH_RETRIES:-3}
  echo ">> pushing $what: $file ($size bytes)"
  attempt=1
  while :; do
    out=$(curl -sS -H 'Expect:' --max-time "${EQ3_PUSH_TIMEOUT:-600}" -X POST \
          -H 'Content-Type: application/octet-stream' --data-binary "@$file" \
          ${AUTH[@]+"${AUTH[@]}"} -w $'\n%{http_code}' "$url" 2>&1)
    http=${out##*$'\n'}
    out=${out%$'\n'*}
    if [ "${http:0:1}" = 2 ]; then
      echo "   board says: $out"
      return 0
    fi
    echo "   attempt $attempt/$tries failed: ${http:-no response} $(jq -r '.error // .message // "no message"' <<<"$out" 2>/dev/null || printf '%s' "${out:-no body}")" >&2
    if [ "$http" = 401 ]; then
      echo "  the board has web auth on: set EQ3_USER and EQ3_PASS" >&2
      return 1
    fi
    if [ "$attempt" -ge "$tries" ]; then
      echo "  the board's own log over /ws says why: node scripts/eq3_wslog.mjs $host 30" >&2
      echo "  suspected and testable in one move: every attached WebSocket client is a" >&2
      echo "  candidate for corruption of this upload. The board serves 4 sockets with" >&2
      echo "  lru_purge_enable on, and its log has shown a WS frame being written to a" >&2
      echo "  reused fd while an upload was open (httpd_ws_send_frame_async on the same" >&2
      echo "  fd that curl was posting to), which is what makes curl report HTTP/0.9." >&2
      echo "  Close the board's web page - and any other page talking to it - and re-run." >&2
      return 1
    fi
    attempt=$((attempt + 1))
    delay=${EQ3_PUSH_RETRY_DELAY:-20}
    echo "   waiting ${delay} s for the board's socket pool to clear"
    sleep "$delay"
  done
}

# Web first, app second: see the header. A half-done pair never leaves a new app
# booting over an erased web partition.
#
# The web half has two routes now, and the per-file one is the default:
#
#   GET  /eqiva/webassets          every asset the board holds, with its size and
#                                  SHA-256, plus one aggregate digest over
#                                  "<path>:<sha256>\n" of all of them, sorted by
#                                  path. The same computation over data/dist
#                                  answers "is the board current" without moving
#                                  176 KB to find out.
#   POST /ota/file?path=/assets/x  one file, written to <path>.part and renamed
#                                  into place. The served name is never
#                                  half-written, so a push that dies mid-body
#                                  costs the one file, not the UI.
#
# The whole-partition route (`/ota/littlefs`) is still there and still the fallback:
# it is what a board with a corrupted or unmounted filesystem needs, and it is what
# --full-web asks for. It is also the route whose failure mode is documented in
# BENCH check 33 - the partition is erased before the body arrives, and an
# interrupted push left GET / answering 404 until the next one landed.
#
# The digest helpers themselves live in _eq3.sh, because scripts/webassets-eq3.sh
# asks the same question without pushing anything.
push_file() {
  local path=$1 file=$2 size out http detail
  local tries attempt delay
  size=$(wc -c <"$file" | tr -d ' ')
  tries=${EQ3_PUSH_RETRIES:-3}
  attempt=1
  while :; do
    out=$(curl -sS -H 'Expect:' --max-time "${EQ3_PUSH_TIMEOUT:-120}" -X POST \
          -H 'Content-Type: application/octet-stream' --data-binary "@$file" \
          ${AUTH[@]+"${AUTH[@]}"} -w $'\n%{http_code}' \
          "http://$host/ota/file?path=$path" 2>&1)
    http=${out##*$'\n'}
    out=${out%$'\n'*}
    if [ "${http:0:1}" = 2 ]; then
      echo "   $path ($size B): $(jq -r '.sha256 // "written"' <<<"$out" 2>/dev/null || printf 'written')"
      return 0
    fi
    detail=$(jq -r '.error // "no message"' <<<"$out" 2>/dev/null || printf '%s' "${out:-no body}")
    echo "   $path: ${http:-no response} $detail" >&2
    if [ "$http" = 401 ]; then
      echo "  the board has web auth on: set EQ3_USER and EQ3_PASS" >&2
      return 1
    fi
    # A full filesystem or a rename failure will not improve on retry. Leave the
    # destructive whole-image fallback to the caller, which only takes it for a
    # failure it knows a full rewrite can fix (classic boards need that when the
    # old hashed assets still occupy the small LittleFS partition).
    case "$detail" in
      *"filesystem write failed"*|*"rename failed"*|*"cannot open the temporary file"*|*"could not replace the existing file"*)
        PUSH_FILE_FALLBACK=1
        return 1
        ;;
    esac
    if [ "$http" = 400 ] || [ "$http" = 413 ]; then
      return 1
    fi
    if [ "$attempt" -ge "$tries" ]; then
      return 1
    fi
    attempt=$((attempt + 1))
    delay=${EQ3_PUSH_RETRY_DELAY:-20}
    echo "   retrying in ${delay} s (attempt $attempt/$tries)" >&2
    sleep "$delay"
  done
}

PUSH_FILE_FALLBACK=0
web_pushed=all
if [ "$MODE" != app ]; then
  if [ "$FULL_WEB" = 1 ]; then
    echo ">> --full-web: pushing the whole filesystem image"
    push littlefs "$WEB_BIN" || {
      echo "STOPPED before rebooting: the web push failed. The board is still running the build it was running; nothing is scheduled to boot differently." >&2
      eq3_record "ota host=$host result=failed stage=web"
      exit 1
    }
  else
    board_json=$(curl -sS --max-time 10 "http://$host/eqiva/webassets" ${AUTH[@]+"${AUTH[@]}"} 2>/dev/null || true)
    board_digest=$(jq -r '.digest // ""' <<<"$board_json" 2>/dev/null || printf '')
    build_digest=$(eq3_web_digest)
    if [ -n "$board_digest" ] && [ "$board_digest" = "$build_digest" ]; then
      echo ">> web assets already current: digest ${board_digest:0:16}… over $(jq -r '.files' <<<"$board_json") files ($(jq -r '.bytes' <<<"$board_json") B); nothing pushed"
      web_pushed=none
    else
      echo ">> web assets differ: board ${board_digest:-not readable} build ${build_digest}"
      echo "   pushing the files that differ, one at a time"
      changed=0
      while IFS=$'\t' read -r sum path; do
        board_sum=$(jq -r --arg p "$path" '.assets[]? | select(.path==$p) | .sha256' <<<"$board_json" 2>/dev/null || printf '')
        if [ "$board_sum" = "$sum" ]; then
          continue
        fi
        changed=$((changed + 1))
        case $path in
          /index.html.gz) local_file=data/dist/index.html.gz ;;
          *) local_file="data/dist${path}" ;;
        esac
        if [ ! -f "$local_file" ]; then
          echo "   no local file for $path" >&2
          web_pushed=failed
          break
        fi
        push_file "$path" "$local_file" || { web_pushed=failed; break; }
      done <<<"$(eq3_web_manifest)"

      if [ "$web_pushed" = failed ]; then
        if [ "$PUSH_FILE_FALLBACK" != 1 ]; then
          echo "STOPPED before rebooting: the per-file web push failed in transport; refusing to erase the working web partition." >&2
          echo "  Close any open board pages / WebSocket clients and re-run, or pass --full-web to rewrite the whole image." >&2
          eq3_record "ota host=$host result=failed stage=web-files"
          exit 1
        fi
        echo ">> per-file push hit a filesystem limitation; falling back to the whole-image push"
        web_pushed=all
        push littlefs "$WEB_BIN" || {
          echo "STOPPED before rebooting: both web routes failed." >&2
          eq3_record "ota host=$host result=failed stage=web-both"
          exit 1
        }
      else
        echo "   $changed file(s) sent; the board did not need the other $(( $(eq3_web_manifest | wc -l | tr -d ' ') - changed ))"
        # Extra files the build no longer produces are reported, not deleted: the
        # page names its chunks, so a stale chunk costs flash and nothing else.
        stale=$(comm -23 <(jq -r '.assets[]?.path' <<<"$board_json" 2>/dev/null | LC_ALL=C sort) \
                          <(eq3_web_manifest | cut -f2 | LC_ALL=C sort) | tr '\n' ' ')
        [ -n "$stale" ] && echo "   on the board but not in this build (harmless, not removed): $stale"
        web_pushed=files
      fi
    fi
  fi
fi
if [ "$MODE" != web ]; then
  push firmware "$APP_BIN" || {
    echo "STOPPED before rebooting: the app push failed. The web image on disk may be newer than the app still running; re-run once the push works." >&2
    eq3_record "ota host=$host result=failed stage=app"
    exit 1
  }
fi

eq3_record "ota host=$host version_before=${version_now:-?} version_after=$version_new slot_before=${slot_now:-?} slot_next=${slot_next:-?} mode=$MODE"

echo ">> rebooting the board"
eq3_post_json "$host" /reboot_device '{}' >/dev/null || {
  echo "the reboot request did not answer; the board may already be gone. Watch for it to come back." >&2
}

# The lease can change across a reboot, so the address is resolved again rather than
# reused: this is the same discovery the script started with, minus the cache entry
# for a board that has just gone away.
rm -f "$EQ3_HOST_FILE"
deadline=$((SECONDS + ${EQ3_OTA_TIMEOUT:-180}))
echo "waiting for the board to come back (up to ${EQ3_OTA_TIMEOUT:-180} s)..."
after=''
while [ $SECONDS -lt $deadline ]; do
  sleep 3
  host=$(eq3_host 2>/dev/null || true)
  [ -n "$host" ] || continue
  after=$(eq3_get_status "$host" 2>/dev/null) || continue
  break
done
if [ -z "$after" ]; then
  echo "TIMEOUT: the board did not answer again within the deadline." >&2
  echo "  The new image was written and made the boot target before the reboot, so either it" >&2
  echo "  is up on a different address, or it is up and its network did not come back. Serial" >&2
  echo "  console is the only complete answer at that point; the previous image is still in" >&2
  echo "  the other slot and can be pushed again over the air." >&2
  eq3_record "ota host=${host:-?} result=timeout after-reboot"
  exit 1
fi
eq3_archive "$host" "$after"

version_after=''
slot_after=''
if [ -n "$WS_RUN" ]; then
  ws=$("$WS_RUN" "$here/eq3_ws.mjs" "$host" sysinfo ota_info 2>/dev/null || true)
  version_after=$(printf '%s\n' "$ws" | jq -r 'select(.type=="sysinfo") | .version' 2>/dev/null | head -1)
  slot_after=$(printf '%s\n' "$ws" | jq -r 'select(.type=="ota_info") | .running_partition' 2>/dev/null | head -1)
fi
echo "board $host is back"
echo "  lock:  $(eq3_summary "$after")"
[ -n "$version_after" ] && echo "  runs:  version=$version_after slot=${slot_after:-?}"

ok=1
# Only an app push can move the version, so a web-only run must not be scored against
# the version this build *would* have had: measured 2026-12-05, a web-only push landed
# correctly and this check then cried MISMATCH over an image that was never sent.
if [ "$MODE" != web ] && [ -n "$version_new" ] && [ -n "$version_after" ] && [ "$version_after" != "$version_new" ]; then
  echo "MISMATCH: expected $version_new, the board reports $version_after" >&2
  ok=0
fi
if [ -n "$slot_now" ] && [ -n "$slot_after" ] && [ "$slot_now" = "$slot_after" ] && [ "$MODE" != web ]; then
  echo "NOTE: still running in $slot_after; the image was not made the boot target" >&2
  ok=0
fi

# The web half, checked over plain HTTP: the asset names the board serves have to be
# the ones this build produced. This is the check that would otherwise be invisible -
# an app update with the old UI on the board looks fine and is not.
if [ "$MODE" != app ]; then
  # The board serves index.html.gz as raw gzip with no Content-Encoding to hint it, so a
  # plain GET hands back binary and the grep below matches nothing: the check silently
  # degraded to "could not compare" on every run. Decompress, and fall back to the raw
  # body in case a build ever serves it plain.
  served=$(curl -sS --max-time 5 "http://$host/" | { gunzip -c 2>/dev/null || cat; } |
    grep -oE 'assets/[^"]+\.(js|css)' | sed 's#^assets/##' | sort -u)
  built=$(gunzip -c data/dist/index.html.gz 2>/dev/null | grep -oE 'assets/[^"]+\.(js|css)' | sed 's#^assets/##' | sort -u)
  if [ -z "$served" ] || [ -z "$built" ]; then
    echo "note: could not compare served assets with the build (served=$(printf '%s' "$served" | wc -w | tr -d ' ') built=$(printf '%s' "$built" | wc -w | tr -d ' '))" >&2
  elif [ "$served" != "$built" ]; then
    echo "MISMATCH: the board serves a different web bundle than this build made" >&2
    diff <(printf '%s\n' "$served") <(printf '%s\n' "$built") | head -8 >&2
    ok=0
  else
    echo "  web:   serving this build's bundle ($(printf '%s\n' "$served" | wc -w | tr -d ' ') assets)"
  fi

  # Bytes, not just names. The board hashes what it holds (`GET /eqiva/webassets`),
  # so this survives the two cases the name comparison cannot decide: a chunk that
  # kept its name and changed its bytes, and a per-file push that answered 200 and
  # did not land.
  after_json=$(curl -sS --max-time 10 "http://$host/eqiva/webassets" ${AUTH[@]+"${AUTH[@]}"} 2>/dev/null || true)
  after_digest=$(jq -r '.digest // ""' <<<"$after_json" 2>/dev/null || printf '')
  build_digest=$(eq3_web_digest)
  if [ -z "$after_digest" ]; then
    echo "note: the board did not answer /eqiva/webassets; the web half is checked by names only" >&2
  elif [ "$after_digest" = "$build_digest" ]; then
    echo "  web:   digest $after_digest over $(jq -r '.files' <<<"$after_json") files matches this build"
  else
    echo "MISMATCH: the board holds $after_digest, this build produces $build_digest" >&2
    jq -r '.assets[]? | "  board \(.path) \(.sha256)"' <<<"$after_json" 2>/dev/null | head -8 >&2
    eq3_web_manifest | while IFS=$'\t' read -r sum path; do printf '  build %s %s\n' "$path" "$sum"; done | head -8 >&2
    ok=0
  fi
fi

if [ "$ok" = 1 ]; then
  echo "OTA confirmed: version=${version_after:-$version_new} slot=${slot_after:-?} host=$host"
  eq3_record "ota host=$host result=confirmed version=${version_after:-$version_new} slot=${slot_after:-?}"
  exit 0
fi
echo "OTA finished with the warnings above; the board is answering, but not with what was expected" >&2
eq3_record "ota host=$host result=mismatch version=${version_after:-?} slot=${slot_after:-?}"
exit 1
