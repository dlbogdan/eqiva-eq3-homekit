#!/usr/bin/env bash
# Build, verify offline, and flash the app AND the web assets.
#
# Two things this script is responsible for, and neither of them involves
# reaching the board over a network:
#
#   1. the two build outputs that must travel together actually do travel
#      together, and
#   2. the filesystem image is internally consistent and built from the current
#      sources.
#   3. a cable app flash pins the boot slot it just wrote, so an earlier over-the-air
#      update cannot leave the board booting the image this run replaced.
#
# Why it exists in the first place: the short form of the command loses the web
# assets.
#
#   idf.py -B build-tinys3 ... app
#   python -m esptool ... write_flash @app-flash_args
#
# `app-flash_args` holds only the app binary; the littlefs image is a separate
# line in `flash_args`. Worse, the `app` target does not build that image at all,
# so build-*/spiffs.bin can keep a days-old timestamp while the source tree has a
# new UI: on 2026-12-02 the board ran yesterday's web UI through several rebuilds
# for exactly this reason. So the build here is `idf.py build`, and the image is
# then checked cold, from the files on disk, before anything is written.
#
# Deliberately NOT done: no HTTP request to the board, no address discovery, no
# assumption that the board has Wi-Fi or that the flashing host can route to it.
# Whether the bytes landed is answered by esptool's own readback hash. What the
# board is running, if you want that answered, is `./scripts/status-eq3.sh` -
# a separate command, run deliberately, when there is a network to talk about.
#
# Usage (from the repository root):
#   ./scripts/flash-eq3.sh                 # build, verify image, flash app + web
#   ./scripts/flash-eq3.sh --verify        # cold-verify the image, flash nothing
#   ./scripts/flash-eq3.sh --web-only      # write just the littlefs partition
#   ./scripts/flash-eq3.sh --app-only      # write just the app; both still build
#   ./scripts/flash-eq3.sh --target pros3  # other bench board
#
# It never touches the lock: it sends no BLE command and no actuation request.

set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
source "$(dirname "${BASH_SOURCE[0]}")/_eq3_idf.sh"

TARGET=tinys3
PORT=${EQ3_PORT:-}
BAUD=${EQ3_BAUD:-460800}
MODE=both
VERIFY_ONLY=0
LFS_BLOCK=${EQ3_LFS_BLOCK:-4096}
LOG_DIR=${EQ3_LOG_DIR:-/tmp/eqiva}

while [ $# -gt 0 ]; do
  case $1 in
    --target)    TARGET=$2; shift 2 ;;
    --port)      PORT=$2; shift 2 ;;
    --baud)      BAUD=$2; shift 2 ;;
    --web-only)  MODE=web; shift ;;
    --app-only)  MODE=app; shift ;;
    --verify)    VERIFY_ONLY=1; shift ;;
    -h|--help)   sed -n '2,37p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *)           echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

BUILD=build-$TARGET
SDKCONFIG=sdkconfig.$TARGET
[ -f "$SDKCONFIG" ] || { echo "no $SDKCONFIG for target $TARGET" >&2; exit 1; }
mkdir -p "$LOG_DIR"

LFS_TOOL=$BUILD/littlefs_py_venv/bin/littlefs-python
IMAGE=$BUILD/spiffs.bin

# ---------------------------------------------------------------------------
# Cold verification: the image against the sources it claims to carry, and
# against itself. Nothing here talks to hardware.
# ---------------------------------------------------------------------------

verify_image() {
  [ -f "$IMAGE" ] || { echo "no $IMAGE: the build did not produce a filesystem image" >&2; return 1; }
  [ -x "$LFS_TOOL" ] || { echo "no $LFS_TOOL: an idf.py build creates that venv" >&2; return 1; }

  # 1. Freshness. This is the trap, caught by mtime: an image older than the web
  #    sources would put an out-of-date UI on the board while looking fine.
  local stale
  stale=$(find data/src data/index.html data/package.json data/bun.lock -type f \
          -newer "$IMAGE" 2>/dev/null | head -3)
  if [ -n "$stale" ]; then
    echo "STALE IMAGE: $IMAGE is older than these web sources:" >&2
    printf '  %s\n' $stale >&2
    echo "the image cannot represent the current tree; not writing it" >&2
    return 1
  fi

  # 1b. Freshness of the bundle that goes into the image, not just of the image.
  #     This is the hole CI=1 opens: the `webui` build target is the thing that runs
  #     `bun install && bun run build`, CI=1 skips that target (it hangs on this
  #     machine), and the littlefs image is regenerated anyway - from whatever
  #     data/dist happens to hold. Measured 2026-12-02: a CI=1 flash wrote the
  #     previous UI to the board, and every check below still passed - the image and
  #     data/dist were stale together, so their names and their bytes agreed.
  local stale_bundle
  # The build writes the page gzipped: data/dist holds index.html.gz, never a plain
  # index.html, and the littlefs image carries the same .gz names - which is what the
  # name and byte comparisons below rely on.
  local dist_page=data/dist/index.html.gz
  if [ ! -f "$dist_page" ]; then
    echo "no $dist_page: build the web UI first" >&2
    echo "  cd data && bun install && bun run build" >&2
    return 1
  fi
  stale_bundle=$(find data/src data/package.json -type f -newer "$dist_page" 2>/dev/null | head -3)
  if [ -n "$stale_bundle" ]; then
    echo "STALE BUNDLE: data/dist is older than these web sources:" >&2
    printf '  %s\n' $stale_bundle >&2
    echo "rebuild it: cd data && bun install && bun run build" >&2
    return 1
  fi

  # 2. Extract the image and read it as the device will see it.
  local tmp
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' RETURN
  "$LFS_TOOL" extract --block-size "$LFS_BLOCK" "$IMAGE" "$tmp" >/dev/null || {
    echo "cannot read $IMAGE as littlefs (block size $LFS_BLOCK?)" >&2
    return 1
  }

  # 3. Names inside the image vs names the build just produced in data/dist.
  #    A mismatch means the image was built from a different dist than the one
  #    on disk - which is what a missing `bun run build` step looks like.
  local in_image in_dist
  [ -d "$tmp/assets" ] || { echo "the image holds no /assets directory" >&2; return 1; }
  in_image=$(cd "$tmp/assets" && ls | sed 's/\.gz$//' | sort)
  in_dist=$(cd data/dist/assets && ls | sed 's/\.gz$//' | sort)
  if [ "$in_image" != "$in_dist" ]; then
    echo "IMAGE/DIST MISMATCH" >&2
    echo "  in image: $(printf '%s ' $in_image)" >&2
    echo "  in dist:  $(printf '%s ' $in_dist)" >&2
    return 1
  fi

  # 3b. Bytes, not just names. Same file name in the image and in data/dist is not
  #     the same file: compare them. This is the check that catches a stale bundle
  #     when the names cannot (see 1b).
  local content_mismatch=0
  for img in "$tmp"/assets/*.gz; do
    base=$(basename "$img")
    if [ ! -f "data/dist/assets/$base" ]; then
      echo "NOT IN DIST: the image holds $base, data/dist/assets does not" >&2
      content_mismatch=1
    elif ! cmp -s "$img" "data/dist/assets/$base"; then
      echo "IMAGE/DIST CONTENT MISMATCH: $base differs from data/dist/assets/$base" >&2
      content_mismatch=1
    fi
  done
  [ "$content_mismatch" = 0 ] || return 1

  # 4. Internal consistency: the index.html inside the image must reference only
  #    assets that are inside the image. A page pointing at a file that is not
  #    there is a blank screen on a phone, and it is invisible from the build log.
  local refs missing=0
  refs=$(gunzip -c "$tmp/index.html.gz" | grep -oE 'assets/[^"]+\.(js|css)' | sed 's#^assets/##' | sort -u)
  [ -n "$refs" ] || { echo "the index inside the image references no assets" >&2; return 1; }
  for ref in $refs; do
    if [ ! -f "$tmp/assets/$ref.gz" ]; then
      echo "MISSING FROM IMAGE: index references assets/$ref, which the image does not hold" >&2
      missing=1
    fi
  done
  [ "$missing" = 0 ] || return 1

  echo "image verified offline:"
  printf '  index.html.gz -> %s\n' $refs
  printf '  %s bytes, block size %s, %s files under /assets\n' \
    "$(wc -c <"$IMAGE" | tr -d ' ')" "$LFS_BLOCK" "$(printf '%s\n' $in_image | wc -l | tr -d ' ')"
  return 0
}

if [ "$VERIFY_ONLY" = 1 ]; then
  verify_image
  exit $?
fi

# ---------------------------------------------------------------------------
# Toolchain, then build.
# ---------------------------------------------------------------------------

if [ -z "$PORT" ]; then
  # The S3 bench boards enumerate as USB-Serial-JTAG (`usbmodem`); a classic ESP32
  # board on a bridge chip does not - the PICO-D4 bench board shows up as
  # /dev/cu.wchusbserial*, and CP210x/FTDI boards as usbserial*/SLAB*.
  PORT=$(ls /dev/cu.usbmodem* /dev/cu.usbserial* /dev/cu.wchusbserial* /dev/cu.SLAB* 2>/dev/null | head -1 || true)
  [ -n "$PORT" ] || { echo "no serial device; plug the board in or pass --port" >&2; exit 1; }
fi

# Resolve the real toolchain commands (an activation leaves idf.py as an alias or
# function, which a script cannot call).
eq3_idf_env || exit 1

# `build`, deliberately not `app`: only this target runs the webui step
# (bun install && bun run build) and regenerates the littlefs image.
#
# The build always runs, including for --web-only and --app-only: those choose
# which partitions get written, not whether the artifacts are current. A
# --web-only that skipped the build would write whatever spiffs.bin happens to be
# on disk, and the freshness check would then refuse to flash at all, which is
# correct but not what anyone meant. An up-to-date tree rebuilds in seconds.
eq3_build "$BUILD" "$SDKCONFIG" "$LOG_DIR/${TARGET}_build.log" || {
  echo "build failed, nothing flashed" >&2
  exit 1
}

verify_image || { echo "verification failed, nothing flashed" >&2; exit 1; }

# ---------------------------------------------------------------------------
# Flash. Offsets and file names come from the build's own flash_args: the three
# bench boards use three partition tables.
# ---------------------------------------------------------------------------

[ -f "$BUILD/flash_args" ] || { echo "no $BUILD/flash_args" >&2; exit 1; }
ARGS=$(sed -n '1p' "$BUILD/flash_args")
PARTS=()
while read -r line; do
  addr=${line%% *}
  file=${line##* }
  case $file in
    spiffs.bin)
      if [ "$MODE" != app ]; then PARTS+=("$addr" "$file"); fi
      ;;
    HomeKey-ESP32.bin)
      if [ "$MODE" != web ]; then PARTS+=("$addr" "$file"); fi
      ;;
    ota_data_initial.bin)
      # A cable app flash has to pin the slot it just wrote. The board may have been
      # updated by air since the last cable run: an OTA moves the boot target to the
      # other slot, so writing only the app (always app0, per flash_args) leaves otadata
      # selecting the slot that was *not* written, and the board goes on running the
      # image the cable run replaced - every write hash-verified, and the script still
      # saying "flashed". Reached on 2026-12-09: an OTA push left the board running
      # app1, and the next cable run would have written app0 underneath it.
      # Written after the app in flash_args order, so the boot target only moves once
      # the image is already in place.
      if [ "$MODE" != web ]; then PARTS+=("$addr" "$file"); fi
      ;;
  esac
done < <(tail -n +2 "$BUILD/flash_args")
[ ${#PARTS[@]} -gt 0 ] || { echo "flash_args listed nothing to write" >&2; exit 1; }

if [ -n "$VENV_PY" ] && "$VENV_PY" -c 'import esptool' >/dev/null 2>&1; then
  TOOL=("$VENV_PY" -m esptool)
elif command -v esptool >/dev/null 2>&1; then
  TOOL=(esptool)
else
  PY=$(command -v python || command -v python3)
  [ -n "$PY" ] || { echo "no python to run esptool" >&2; exit 1; }
  TOOL=("$PY" -m esptool)
fi

# Chip and entry reset follow the build's own target, not the board name. The S3
# bench boards are on USB-Serial-JTAG, where `usb_reset` is the only reliable way
# in; a classic ESP32 on a UART bridge is entered by the DTR/RTS auto-download
# circuit, which is `default_reset` and nothing else.
CHIP=$(sed -n 's/^CONFIG_IDF_TARGET="\(.*\)"$/\1/p' "$SDKCONFIG" | head -1)
[ -n "$CHIP" ] || { echo "no CONFIG_IDF_TARGET in $SDKCONFIG" >&2; exit 1; }
case $CHIP in
  esp32) BEFORE=default_reset ;;
  *)     BEFORE=usb_reset ;;
esac

echo "flashing to $PORT: ${PARTS[*]}"
# --after watchdog_reset, never hard_reset: on the S3's USB-Serial-JTAG the modem
# lines are boot strapping (DTR drives IO0), and a hard reset there has caused
# resets at moments nobody asked for.
# flash_args names its files relative to the build directory, so esptool runs
# from there; the log path is absolute to keep that harmless.
(
  cd "$BUILD"
  "${TOOL[@]}" --chip "$CHIP" -p "$PORT" -b "$BAUD" \
    --before "$BEFORE" --after watchdog_reset --connect-attempts 3 \
    write_flash $ARGS "${PARTS[@]}"
) >"$LOG_DIR/${TARGET}_flash.log" 2>&1 || {
  tail -15 "$LOG_DIR/${TARGET}_flash.log" >&2
  echo "flash failed" >&2
  exit 1
}

# esptool verifies each region by reading it back and comparing digests. That is
# the only claim this script makes about the board.
grep -E 'Wrote|Hash of data verified' "$LOG_DIR/${TARGET}_flash.log"
echo "flashed and read back by esptool; whether the board is reachable is not this script's business"
