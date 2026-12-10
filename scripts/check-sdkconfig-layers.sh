#!/usr/bin/env bash
# Do the config layers actually reach the build?
#
#   ./scripts/check-sdkconfig-layers.sh                 # every build-*/ directory
#   ./scripts/check-sdkconfig-layers.sh build-tinys3    # just these
#
# Why this exists. ESP-IDF reads its layer files (`sdkconfig.defaults`,
# `sdkconfig.defaults.<name>`) *first*, then loads the generated `sdkconfig.<target>`
# on top, so every value already written in that generated file wins - the layer
# file only ever reaches a symbol that is new to it. That is invisible until a
# layer change silently does nothing, which is how the tree stood on 2026-12-09:
# `sdkconfig.defaults` sets `CONFIG_ESP_WIFI_IRAM_OPT=n` (the change measured at
# -30 KB of static D/IRAM in docs/eqiva/BENCH.md "Memory") and the TinyS3 build
# still had it `y`; `sdkconfig.defaults.tinys3` sets `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y`
# and its paired `CONFIG_ESP_PANIC_HANDLER_IRAM=n` (the 17,052 B internal-heap
# pair) and the board in service carried neither. 15 of that target's layer
# symbols were not in effect.
#
# Second finding, same shape: which layer files apply is a CMake cache entry
# (`SDKCONFIG_DEFAULTS`), and `eq3_build` used to pass only `-D SDKCONFIG=`. The
# entry in `build-tinys3/CMakeCache.txt` read `sdkconfig.defaults;sdkconfig.defaults.tinys3`,
# which is what a hand-run `idf.py -D SDKCONFIG_DEFAULTS=...` had left behind on
# 2026-12-06 or earlier - so a build directory could be reading a layer set nobody
# chose, and three build directories were reading three different sets. Fixed
# 2026-12-10: `eq3_build` now names the layers from scripts/_eq3_profiles.sh, and
# this script compares each cache against that table and reports DRIFT when they
# disagree (docs/eqiva/PROFILES.md).
#
# A symbol the layers name and the generated file does not contain at all is
# reported apart: that is usually an option the target's Kconfig does not have
# (CONFIG_IEEE802154_ENABLED, CONFIG_SPI_MASTER_IN_IRAM on the classic target), or
# one made invisible by a dependency another layer chose (SPIRAM_IGNORE_NOTFOUND
# depends on !SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY), which is not drift. Values
# that differ are.
set -euo pipefail

# The profile table, so this script can say which layer set a build directory
# *should* be reading rather than only printing the one it happens to be reading.
# shellcheck source=/dev/null
source "$(dirname "${BASH_SOURCE[0]}")/_eq3_profiles.sh"

dirs=("$@")
if [ ${#dirs[@]} -eq 0 ]; then
  dirs=()
  for d in build-*; do [ -f "$d/CMakeCache.txt" ] && dirs+=("$d"); done
fi
[ ${#dirs[@]} -gt 0 ] || { echo "no build-*/CMakeCache.txt to read" >&2; exit 1; }

fail=0
for d in "${dirs[@]}"; do
  cache=$d/CMakeCache.txt
  [ -f "$cache" ] || { echo "== $d: no CMakeCache.txt, skipping" >&2; continue; }

  sdk=$(sed -n 's/^SDKCONFIG:[A-Z]*=\(.*\)$/\1/p' "$cache" | head -1)
  [ -n "$sdk" ] || sdk=$(sed -n 's/^SDKCONFIG:UNINITIALIZED=\(.*\)$/\1/p' "$cache" | head -1)
  [ -n "$sdk" ] || sdk=$d/sdkconfig
  layers=$(sed -n 's/^SDKCONFIG_DEFAULTS:[A-Z]*=\(.*\)$/\1/p' "$cache" | head -1)
  [ -n "$layers" ] || layers=$(sed -n 's/^SDKCONFIG_DEFAULTS:UNINITIALIZED=\(.*\)$/\1/p' "$cache" | head -1)
  [ -n "$layers" ] || layers='sdkconfig.defaults'

  echo "== $d"
  echo "   sdkconfig: $sdk"
  echo "   layers:    ${layers//;/  +  }"

  # The layer set is a finding, not a footnote. Which layers apply used to be
  # whatever a hand-run `idf.py -D SDKCONFIG_DEFAULTS=...` left in this cache, so a
  # build directory could be reading a set no file in the repository chose - and
  # IDF's own default is `sdkconfig.defaults` alone, with no per-target layer at
  # all. scripts/_eq3_profiles.sh is the table that says what a profile reads.
  profile=${d#build-}
  want_layers=$(eq3_profile_layers "$profile" 2>/dev/null || true)
  if [ -z "$want_layers" ]; then
    echo "   note:      '$profile' is not a profile in scripts/_eq3_profiles.sh, so" \
         "nothing here says what layers it should read"
  elif [ "$want_layers" != "$layers" ]; then
    echo "   DRIFT     layer set: this cache reads ${layers//;/ + }," \
         "but profile '$profile' is built from ${want_layers//;/ + }" >&2
    echo "             fix: build it through scripts/flash-eq3.sh --target $profile," \
         "which passes -D SDKCONFIG_DEFAULTS" >&2
    fail=1
    # No `continue`: the symbol comparison below runs against the layers this
    # build *actually* read, which is where the consequences of the wrong set show
    # up - the ProS3's IDF-stock stack sizes were exactly that.
  fi
  if [ ! -f "$sdk" ]; then
    echo "   no generated file to compare" >&2
    fail=1
    continue
  fi

  out=$(awk -v LAYERS="$layers" '
    function load(f,   line, t, m) {
      order[++nf] = f
      while ((getline line < f) > 0) {
        t = line; gsub(/^[ \t]+|[ \t]+$/, "", t)
        if (t == "" || substr(t, 1, 1) == "#") {
          if (match(t, /^#[ \t]*CONFIG_[A-Za-z0-9_]+[ \t]+is not set/)) {
            m = substr(t, 3); sub(/[ \t].*$/, "", m)
            want[m] = "(not set)"; src[m] = f
          }
          continue
        }
        if (match(t, /^CONFIG_[A-Za-z0-9_]+=/)) {
          key = t; sub(/=.*$/, "", key)
          val = substr(t, RLENGTH + 1)
          want[key] = val; src[key] = f
        }
      }
      close(f)
    }
    function rank(f,   i) { for (i = 1; i <= nf; i++) if (order[i] == f) return i; return 0 }
    function stem(k) { sub(/_[^_]*$/, "", k); return k }
    # A choice is satisfied by naming the member it wants; the members the earlier
    # layer named stay unset on purpose (sdkconfig.defaults asks for FLASHSIZE_4MB,
    # the board layer asks for FLASHSIZE_8MB, and only one of them can be built).
    function choice_taken(k,   k2) {
      for (k2 in want)
        if (k2 != k && want[k2] == "y" && rank(src[k2]) > rank(src[k]) && stem(k2) == stem(k)) return 1
      return 0
    }
    BEGIN { n = split(LAYERS, files, ";"); for (i = 1; i <= n; i++) if (files[i] != "") load(files[i]) }
    {
      t = $0; gsub(/^[ \t]+|[ \t]+$/, "", t)
      if (match(t, /^CONFIG_[A-Za-z0-9_]+=/)) {
        key = t; sub(/=.*$/, "", key); got[key] = substr(t, RLENGTH + 1)
      } else if (match(t, /^#[ \t]*CONFIG_[A-Za-z0-9_]+[ \t]+is not set/)) {
        m = substr(t, 3); sub(/[ \t].*$/, "", m); got[m] = "(not set)"
      }
    }
    END {
      drift = 0; missing = 0; named = 0
      for (k in want) {
        named++
        expected = (want[k] == "n") ? "(not set)" : want[k]
        if (!(k in got)) { absent[++missing] = k " (layer " want[k] ", symbol not present in the generated config)"; continue }
        if (got[k] != expected) {
          if (want[k] == "y" && got[k] == "(not set)" && choice_taken(k))
            print "   choice " k ": a later layer names the sibling that was built instead"
          else { print "   DRIFT  " k ": layer " want[k] " [" src[k] "] -> built " got[k]; drift++ }
        }
      }
      for (i = 1; i <= missing; i++) print "   absent " absent[i]
      print "   " named " layer symbols, " drift " not in effect"
      if (drift) exit 1
    }
  ' "$sdk") || fail=1
  echo "$out"
done

exit $fail
