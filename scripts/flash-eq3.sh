#!/usr/bin/env bash
# Build and flash the app AND the web assets, then prove what is on the board.
#
# Why this exists, and why it is not just `idf.py app`:
#
#   idf.py -B build-tinys3 ... app
#   python -m esptool ... write_flash @app-flash_args
#
# never delivers a web change. `app-flash_args` holds only the app binary; the
# littlefs image is a separate line in `flash_args`. Worse, the `app` target does
# not build that image at all, so build-*/spiffs.bin can keep a days-old
# timestamp while the source tree has a new UI: on 2026-12-02 the board ran
# yesterday's web UI through several rebuilds for exactly this reason. So here
# the build is `idf.py build`, the flash list is taken from `flash_args`, and the
# last step compares the asset name inside the image with the asset name the
# board itself serves. Only that comparison settles what is running.
#
# Usage (from the repository root):
#   ./scripts/flash-eq3.sh                 # build, flash app + web, verify
#   ./scripts/flash-eq3.sh --web-only      # flash just the littlefs partition
#   ./scripts/flash-eq3.sh --check         # verify only, build and flash nothing
#   ./scripts/flash-eq3.sh --target pros3  # other bench board
#
# It never touches the lock: no BLE command is sent, and reading /eqiva/status is
# a GET.

set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

# shellcheck source=_eq3.sh
source "$(dirname "${BASH_SOURCE[0]}")/_eq3.sh"

TARGET=tinys3
PORT=${EQ3_PORT:-}
BAUD=${EQ3_BAUD:-460800}
WAIT=${EQ3_WAIT:-20}
MODE=both
CHECK_ONLY=0
LFS_BLOCK=${EQ3_LFS_BLOCK:-4096}
IDF_EXPORT=${EQ3_IDF_EXPORT:-$HOME/.espressif/tools/activate_idf_v5.5.5.sh}

while [ $# -gt 0 ]; do
  case $1 in
    --target)   TARGET=$2; shift 2 ;;
    --port)     PORT=$2; shift 2 ;;
    --baud)     BAUD=$2; shift 2 ;;
    --wait)     WAIT=$2; shift 2 ;;
    --web-only) MODE=web; shift ;;
    --app-only) MODE=app; shift ;;
    --check)    CHECK_ONLY=1; shift ;;
    -h|--help)  sed -n '2,25p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' ; exit 0 ;;
    *)          echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

BUILD=build-$TARGET
SDKCONFIG=sdkconfig.$TARGET
[ -f "$SDKCONFIG" ] || { echo "no $SDKCONFIG for target $TARGET" >&2; exit 1; }
mkdir -p "$EQ3_LOG_DIR"

# The newest thing that belongs in the filesystem image. If spiffs.bin is older
# than this, the image is stale and flashing it would put an old UI on the board.
web_newest() {
  find data/src data/index.html data/package.json data/bun.lock -type f \
    -newer "$BUILD/spiffs.bin" 2>/dev/null | head -3
}

image_assets() {
  local tool=$BUILD/littlefs_py_venv/bin/littlefs-python
  [ -x "$tool" ] || { echo "(no littlefs-python in $BUILD, run an idf.py build first)" >&2; return 1; }
  "$tool" list --block-size "$LFS_BLOCK" "$BUILD/spiffs.bin" 2>/dev/null |
    sed -n 's#^/assets/\(.*\)\.gz$#\1#p'
}

board_assets() {
  local host=$1
  curl -s --compressed --max-time 8 "http://$host/" |
    grep -oE 'assets/[A-Za-z0-9._-]+\.(js|css)' | sed 's#^assets/##' | sort -u
}

if [ "$CHECK_ONLY" = 0 ]; then
  if [ -z "$PORT" ]; then
    PORT=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true)
    [ -n "$PORT" ] || { echo "no /dev/cu.usbmodem* device; plug the board in or pass --port" >&2; exit 1; }
  fi

  # Toolchain. After an activation `idf.py` is a shell alias or function, which a
  # script cannot call, so resolve the real command instead: the IDF venv's python
  # and $IDF_PATH/tools/idf.py. The activation script's `-e` form prints the
  # environment it would set without the script having to be sourced (it refuses
  # to be sourced from a script and would exit this one silently).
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
      # PATH and SYSTEM_PATH are printed separately: the tools directories and
      # the caller's original PATH. Exporting PATH from the first line alone
      # would drop /usr/bin and break every later command, so combine them.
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
    echo "cannot find the ESP-IDF toolchain: IDF_PATH=$IDF_PATH python=$VENV_PY" >&2
    echo "set EQ3_IDF_EXPORT to the activate_idf_*.sh for the pinned version" >&2
    exit 1
  fi

  # `build`, deliberately not `app`: this is the target that runs the webui step
  # (bun install && bun run build) and regenerates the littlefs image.
  if [ "$MODE" != web ]; then
    echo "building $TARGET (log: $EQ3_LOG_DIR/${TARGET}_build.log)"
    "${IDF_CMD[@]}" -B "$BUILD" -D SDKCONFIG="$SDKCONFIG" build \
      >"$EQ3_LOG_DIR/${TARGET}_build.log" 2>&1 || {
      grep -E 'error:|FAILED:' "$EQ3_LOG_DIR/${TARGET}_build.log" | head -10
      echo "build failed, nothing flashed" >&2
      exit 1
    }
  else
    [ -f "$BUILD/spiffs.bin" ] || { echo "no $BUILD/spiffs.bin: run without --web-only first" >&2; exit 1; }
  fi

  if [ "$MODE" != app ] && [ ! -f "$BUILD/spiffs.bin" ]; then
    echo "no $BUILD/spiffs.bin: the build did not produce a filesystem image" >&2
    echo "(the webui step needs bun; see $EQ3_LOG_DIR/${TARGET}_build.log)" >&2
    exit 1
  fi

  if stale=$(web_newest) && [ -n "$stale" ]; then
    echo "WARNING: $BUILD/spiffs.bin is older than these web sources:" >&2
    printf '  %s\n' $stale >&2
    echo "the image is stale; the board would run an out-of-date UI. Not flashing it." >&2
    exit 1
  fi

  # Take offsets and file names from the build's own flash_args rather than
  # hardcoding them: the three bench boards use three partition tables.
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

  # esptool: the IDF venv has it, and `python -m esptool` from that venv is the
  # version that matches the pinned IDF. A standalone esptool on PATH is used
  # only if the venv cannot provide it.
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
  # --after watchdog_reset, never hard_reset: on the S3's USB-Serial-JTAG the
  # modem lines are boot strapping (DTR drives IO0), and a hard reset there has
  # been the cause of resets at moments nobody asked for.
  # flash_args names its files relative to the build directory, so esptool runs
  # from there; the log path is absolute to keep that harmless.
  (
    cd "$BUILD"
    "${TOOL[@]}" --chip esp32s3 -p "$PORT" -b "$BAUD" \
      --before usb_reset --after watchdog_reset --connect-attempts 3 \
      write_flash $ARGS "${PARTS[@]}"
  ) >"$EQ3_LOG_DIR/${TARGET}_flash.log" 2>&1 || {
    tail -15 "$EQ3_LOG_DIR/${TARGET}_flash.log" >&2
    echo "flash failed" >&2
    exit 1
  }
  grep -E 'Wrote|Hash of data verified' "$EQ3_LOG_DIR/${TARGET}_flash.log"
  echo "waiting ${WAIT}s for the board to join Wi-Fi"
  sleep "$WAIT"
fi

# Verification: the point of the whole script. An asset name inside the image
# that the board does not serve means the filesystem never made it in. Only
# meaningful when this run wrote that partition: after --app-only a mismatch is
# expected and would be a lie to report as a failure.
if [ "$MODE" = app ]; then
  echo "app only: web assets were not written, so the UI on the board is unchanged"
else
  IN_IMAGE=$(image_assets || true)
  [ -n "$IN_IMAGE" ] || { echo "could not list $BUILD/spiffs.bin" >&2; exit 1; }

  if ! HOST=$(eq3_host); then
    echo "flashed, but the board is not reachable over Wi-Fi, so its own copy of the" \
         "UI could not be compared. Asset names in the image:" >&2
    printf '  %s\n' $IN_IMAGE >&2
    exit 1
  fi

  ON_BOARD=$(board_assets "$HOST" | tr '\n' ' ')
  eq3_record "flash-eq3 verify host=$HOST image=$(printf '%s' "$IN_IMAGE" | tr '\n' ',')"
  echo "image:  $(printf '%s ' $IN_IMAGE)"
  echo "board:  $(printf '%s ' $ON_BOARD)"
  for name in $IN_IMAGE; do
    case " $ON_BOARD " in
      *" $name "*) echo "verified: $name is what the board serves" ;;
      *) echo "NOT VERIFIED: $name is in the image but the board serves something else" >&2; exit 1 ;;
    esac
  done
fi

# The safety-relevant state, printed every time so a flash can never be followed
# by an assumption about what the board will do to the bolt.
HOST=${HOST:-$(eq3_host || true)}
if [ -n "$HOST" ]; then
  eq3_archive "$HOST" "$(eq3_get_status "$HOST")"
  echo "board:  $(eq3_summary "$(eq3_get_status "$HOST")")"
fi
