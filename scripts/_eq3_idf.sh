# shellcheck shell=bash
# Toolchain activation and the build, shared by the flash and OTA scripts.
# Sourced, not run.
#
# Why a library: after an IDF activation, `idf.py` and `esptool.py` are shell
# aliases or functions, which a script cannot call, so the real commands have to be
# resolved - and the activation script refuses to be sourced from a script, so its
# `-e` form (which prints the environment it would set) has to be parsed instead.
# That is the fiddliest part of the whole toolchain dance and it must not exist
# twice: a drift here means one entry point builds while the other does not.

# The profile table: which SoC and which config layers each board name means.
# Sourced here so that every build path, and nothing outside a build path, decides
# what a build reads.
# shellcheck source=/dev/null
source "$(dirname "${BASH_SOURCE[0]}")/_eq3_profiles.sh"

# Sets IDF_PATH, IDF_PYTHON_ENV_PATH and PATH from the pinned activation script,
# or - for a hand-set IDF_PATH - from a probe of the two known Python-env layouts
# plus export.sh, and leaves IDF_CMD / VENV_PY set for the caller. EQ3_IDF_EXPORT
# names the activation script for the pinned IDF version. That script is eim's:
# it exists only where eim installed the matching IDF version. The Linux build
# machine has never had one - v5.5.5 included - so the -f check skips it there
# and the IDF_PATH probe below is the real route; the default names the script
# an eim install of the pinned floor would generate.
eq3_idf_env() {
  local idf_export=${EQ3_IDF_EXPORT:-$HOME/.espressif/tools/activate_idf_v5.5.6.sh}

  if [ -z "${IDF_PATH:-}" ] && [ -f "$idf_export" ]; then
    local idf_new_path='' idf_sys_path='' line name value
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
    done < <("$idf_export" -e 2>/dev/null)
    [ -z "$idf_new_path" ] || PATH="$idf_new_path${idf_sys_path:+:$idf_sys_path}:$PATH"
  fi

  # A half-configured environment is the common way this fails, and it fails late.
  # IDF_PATH set by hand - inherited from a shell, or exported to run one script -
  # gives idf.py somewhere to look but leaves cmake, ninja and the xtensa toolchain
  # off PATH, so idf.py dies with `"cmake" must be available on the PATH` *after*
  # eq3_build has already announced the build. Measured 2026-12-11:
  # `ota-eq3.sh --target pico32` got as far as the board's own version check
  # (`eqiva-bolt-decide-2026-12-05-12` on app1), started the build, and failed there.
  # IDF's `export.sh` sets the rest of what idf.py needs and is sourceable, unlike
  # the install.sh-generated activate script above, so it is the fallback here.
  #
  # export.sh has a second, quieter trap of the same kind: idf_tools.py resolves
  # the Python environment from IDF_PYTHON_ENV_PATH or from the install default
  # (~/.espressif/python_env/idf<ver>_py<ver>_env) and fatals when neither
  # exists, which lands in the build log as ".../bin/python doesn't exist! Please
  # run the install script". A tree whose IDF was installed beside its Python
  # environment - $IDF_PATH/../python_env, this machine's layout - hits exactly
  # that. Measured 2026-12-11: ota-eq3.sh --target pico32 announced the build and
  # died in that check, while a working py3.12 env (esptool 4.14.0) sat one
  # directory up from IDF_PATH and nothing had pointed at it. Probe the two known
  # layouts before sourcing export.sh; a hit must be a real executable, and the
  # VENV_PY resolution below re-checks it anyway.
  if [ -z "${IDF_PYTHON_ENV_PATH:-}" ] && [ -n "${IDF_PATH:-}" ]; then
    local env_cand
    for env_cand in "${IDF_PATH%/*}/python_env" "$HOME"/.espressif/python_env/idf*_env; do
      [ -x "$env_cand/bin/python" ] && { export IDF_PYTHON_ENV_PATH=$env_cand; break; }
    done
  fi

  if [ -n "${IDF_PATH:-}" ] && [ -f "$IDF_PATH/tools/idf.py" ] && [ -f "$IDF_PATH/export.sh" ]; then
    local missing='' tool
    for tool in cmake ninja; do
      command -v "$tool" >/dev/null 2>&1 || missing="$missing $tool"
    done
    if [ -n "$missing" ]; then
      echo "sourcing $IDF_PATH/export.sh for:${missing}" >&2
      # shellcheck source=/dev/null
      . "$IDF_PATH/export.sh" >/dev/null 2>&1 || true
    fi
  fi

  VENV_PY=${IDF_PYTHON_ENV_PATH:+$IDF_PYTHON_ENV_PATH/bin/python}
  [ -n "$VENV_PY" ] && [ -x "$VENV_PY" ] || VENV_PY=$(command -v python3 || true)
  if [ -n "${IDF_PATH:-}" ] && [ -f "$IDF_PATH/tools/idf.py" ] && [ -n "$VENV_PY" ]; then
    IDF_CMD=("$VENV_PY" "$IDF_PATH/tools/idf.py")
    return 0
  fi
  echo "cannot find the ESP-IDF toolchain: IDF_PATH=${IDF_PATH:-unset} python=${VENV_PY:-none}" >&2
  echo "set EQ3_IDF_EXPORT to the activate_idf_*.sh for the pinned version" >&2
  return 1
}

# Full `idf.py build`, deliberately not `app`: only the full target runs the webui
# step (bun install && bun run build) and regenerates the littlefs image. An `app`
# build leaves build-*/spiffs.bin holding an old image with a plausible timestamp,
# which is how a board ran yesterday's web UI through several rebuilds on
# 2026-12-02.
#
# A changed Kconfig file or sdkconfig.defaults* is picked up only by a cmake
# re-configure, and `idf.py build` does not force one: measured 2026-12-09, a new
# Kconfig option and its line in `sdkconfig.defaults.esp32` built green while
# `build-pico32/config/sdkconfig.h` still carried the Dec 6 config, because the
# cache variables had not changed and the kconfig step never re-ran. Same class of
# trap as the stale littlefs image below: the build succeeds, and the setting you
# just made is simply not in it. So the inputs are compared against the generated
# header by mtime, and a stale config forces the re-configure rather than being
# trusted to it.
#
# usage: eq3_build <build-dir> <sdkconfig> <log-file>
eq3_build() {
  local build=$1 sdkconfig=$2 log=$3
  echo "building (log: $log)"

  # Which config layers this build reads is decided here, from the profile the
  # build directory is named after. It used to be whatever a hand-run `idf.py -D
  # SDKCONFIG_DEFAULTS=...` left in that directory's CMakeCache.txt, which is how
  # three build directories came to be built from three layer sets nobody chose
  # (scripts/_eq3_profiles.sh, docs/eqiva/PROFILES.md).
  local profile=${build#build-} layers
  layers=$(eq3_profile_layers "$profile") || {
    echo "no layer set for build directory '$build': unknown profile '$profile' (known: $(eq3_profiles | tr ' ' ', '))" >&2
    return 1
  }
  eq3_profile_check "$profile" || return 1
  local target
  target=$(eq3_profile_target "$profile") || {
    echo "no target for profile '$profile'" >&2
    return 1
  }
  echo "profile: $profile  target: $target  layers: $layers"

  local stamp=$build/config/sdkconfig.h stale=''
  if [ -f "$stamp" ]; then
    stale=$(find . \( -name 'build*' -o -name node_modules -o -name .git \) -prune -o \
                 \( -name 'Kconfig*' -o -name 'sdkconfig.defaults*' \) -newer "$stamp" -print |
            head -5)
  fi
  if [ -n "$stale" ]; then
    echo "Kconfig or sdkconfig.defaults newer than $stamp, re-configuring first:" >&2
    printf '  %s\n' $stale >&2
    "${IDF_CMD[@]}" -B "$build" -D IDF_TARGET="$target" -D SDKCONFIG="$sdkconfig" \
        -D SDKCONFIG_DEFAULTS="$layers" reconfigure >>"$log" 2>&1 || {
      grep -E 'error:|FAILED:' "$log" | head -10
      return 1
    }
  fi

  "${IDF_CMD[@]}" -B "$build" -D IDF_TARGET="$target" -D SDKCONFIG="$sdkconfig" \
      -D SDKCONFIG_DEFAULTS="$layers" build >"$log" 2>&1 || {
    grep -E 'error:|FAILED:' "$log" | head -10
    return 1
  }
  return 0
}

# The firmware version stamped into a built app image, and its build time, read
# out of the esp_app_desc_t that sits inside the binary. The board reports the same
# string on `sysinfo`, which is what makes an over-the-air update checkable: compare
# what was built against what the board says it is running.
#
# The field order was confirmed against a running board rather than trusted from the
# header: version at +16 matched `sysinfo.version` exactly (eq3_ws.mjs, 2026-12-04,
# both answering `eqiva-onboarding-iphone-2026-12`), app name at +48, build time at
# +80, IDF version at +112, ELF digest at +144.
#
# usage: eq3_app_desc <bin>  ->  "version<TAB>time<TAB>name<TAB>sha256"
eq3_app_desc() {
  local bin=$1
  [ -f "$bin" ] || { echo "no $bin" >&2; return 1; }
  "$(_eq3_python)" - "$bin" <<'PY'
import struct, sys
data = open(sys.argv[1], 'rb').read()
off = data.find(struct.pack('<I', 0xABCD5432))
if off < 0:
    sys.exit('no app descriptor in ' + sys.argv[1])


def field(i):
    return data[off + i:off + i + 32].split(b'\0')[0].decode('ascii', 'replace')


print('\t'.join([field(16), field(80), field(48), data[off + 144:off + 176].hex()]))
PY
}

_eq3_python() {
  local py=${IDF_PYTHON_ENV_PATH:+$IDF_PYTHON_ENV_PATH/bin/python}
  [ -n "$py" ] && [ -x "$py" ] || py=$(command -v python3 || command -v python)
  [ -n "$py" ] || { echo "no python available" >&2; return 1; }
  printf '%s\n' "$py"
}
