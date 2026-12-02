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

TARGET=tinys3
PORT=${EQ3_PORT:-}
BAUD=${EQ3_BAUD:-460800}
MODE=both
VERIFY_ONLY=0
LFS_BLOCK=${EQ3_LFS_BLOCK:-4096}
LOG_DIR=${EQ3_LOG_DIR:-/tmp/eqiva}
IDF_EXPORT=${EQ3_IDF_EXPORT:-$HOME/.espressif/tools/activate_idf_v5.5.5.sh}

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
  PORT=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true)
  [ -n "$PORT" ] || { echo "no /dev/cu.usbmodem* device; plug the board in or pass --port" >&2; exit 1; }
fi

# After an activation `idf.py` and `esptool.py` are shell aliases or functions,
# which a script cannot call, so resolve the real commands: the IDF venv's python
# and $IDF_PATH/tools/idf.py. The activation script's `-e` form prints the
# environment it would set without the script being sourced - it refuses to be
# sourced from a script, and would exit this one silently.
if [ -z "${IDF_PATH:-}" ] && [ -f "$IDF_EXPORT" ]; then
  idf_new_path=''
  idf_sys_path=''
  while IFS= read -r line; do
    case $line in
      *=*) ;;
      *) continue ;;
    esac
    name=${line%%=*}
    value=${line#*=}
    # PATH and SYSTEM_PATH are printed separately: tool directories and the
    # caller's original PATH. Exporting PATH from the first alone drops /usr/bin
    # and every later command dies with "grep: command not found".
    case $name in
      PATH) idf_new_path=$value ;;
      SYSTEM_PATH) idf_sys_path=$value ;;
      *) export "$name=$value" ;;
    esac
  done < <("$IDF_EXPORT" -e 2>/dev/null)
  [ -z "$idf_new_path" ] || PATH="$idf_new_path${idf_sys_path:+:$idf_sys_path}:$PATH"
fi

VENV_PY=${IDF_PYTHON_ENV_PATH:+$IDF_PYTHON_ENV_PATH/bin/python}
[ -n "$VENV_PY" ] && [ -x "$VENV_PY" ] || VENV_PY=$(command -v python3 || true)
if [ -n "${IDF_PATH:-}" ] && [ -f "$IDF_PATH/tools/idf.py" ] && [ -n "$VENV_PY" ]; then
  IDF_CMD=("$VENV_PY" "$IDF_PATH/tools/idf.py")
else
  echo "cannot find the ESP-IDF toolchain: IDF_PATH=${IDF_PATH:-unset} python=${VENV_PY:-none}" >&2
  echo "set EQ3_IDF_EXPORT to the activate_idf_*.sh for the pinned version" >&2
  exit 1
fi

# `build`, deliberately not `app`: only this target runs the webui step
# (bun install && bun run build) and regenerates the littlefs image.
#
# The build always runs, including for --web-only and --app-only: those choose
# which partitions get written, not whether the artifacts are current. A
# --web-only that skipped the build would write whatever spiffs.bin happens to be
# on disk, and the freshness check would then refuse to flash at all, which is
# correct but not what anyone meant. An up-to-date tree rebuilds in seconds.
echo "building $TARGET (log: $LOG_DIR/${TARGET}_build.log)"
"${IDF_CMD[@]}" -B "$BUILD" -D SDKCONFIG="$SDKCONFIG" build \
  >"$LOG_DIR/${TARGET}_build.log" 2>&1 || {
  grep -E 'error:|FAILED:' "$LOG_DIR/${TARGET}_build.log" | head -10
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

echo "flashing to $PORT: ${PARTS[*]}"
# --after watchdog_reset, never hard_reset: on the S3's USB-Serial-JTAG the modem
# lines are boot strapping (DTR drives IO0), and a hard reset there has caused
# resets at moments nobody asked for.
# flash_args names its files relative to the build directory, so esptool runs
# from there; the log path is absolute to keep that harmless.
(
  cd "$BUILD"
  "${TOOL[@]}" --chip esp32s3 -p "$PORT" -b "$BAUD" \
    --before usb_reset --after watchdog_reset --connect-attempts 3 \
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
