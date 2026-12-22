# shellcheck shell=bash
# What a profile is: the board name, the SoC it builds for, the config file it
# generates, and the config layers it reads. The one place that says so.
# Sourced, not run.
#
# Why this exists as a file rather than as whatever each build happens to do.
# ESP-IDF only ever reads `sdkconfig.defaults` by itself: tools/cmake/project.cmake
# (lines 668-674 in the pinned v5.5.6) adds that one file and nothing else, so
# `sdkconfig.defaults.esp32s3` or `sdkconfig.defaults.tinys3` apply only if someone
# names them on the command line. Nothing in this repository used to name them:
# `eq3_build` passed only `-D SDKCONFIG=`, so the layer set a build used was
# whatever a hand-run `idf.py -D SDKCONFIG_DEFAULTS=...` had left in that build
# directory's CMakeCache.txt. Three build directories, three different layer sets,
# none of them chosen by anything readable - and because IDF loads the generated
# `sdkconfig.<name>` on top of the layers, a symbol written there once wins forever.
# That is how the ProS3 profile ended up with IDF's stock stack sizes (ipc 1,280 B,
# nimble_host 4,096 B, idle 1,536 B) while the other two profiles carried the
# measured ones (3,072 / 5,120 / 2,048), and how two "S3" profiles came to differ in
# 17 symbols of a 2,404-symbol config. scripts/check-sdkconfig-layers.sh now checks
# the cache against this table; docs/eqiva/PROFILES.md explains the layout.
#
# Layer roles, in load order:
#   sdkconfig.defaults                 every profile: the shared policy
#   sdkconfig.defaults.<IDF_TARGET>    per SoC: what follows from the chip and the
#                                      memory policy (PSRAM placement, coredump)
#   sdkconfig.defaults.<profile>       per board: flash size, partition table, and
#                                      the fitted-hardware feature switches

eq3_profiles() {
  echo "pico32 tinys3 pros3 esp32psram"
}

# usage: eq3_profile_target <profile>
eq3_profile_target() {
  case $1 in
    pico32|esp32psram) echo esp32 ;;
    tinys3|pros3) echo esp32s3 ;;
    *) return 1 ;;
  esac
}

# usage: eq3_profile_layers <profile>   ->  semicolon-separated, in load order
# Written out per profile rather than composed from the name, so the odd case is
# visible: the classic target has exactly one board in this tree, so
# sdkconfig.defaults.esp32 is both its target layer and its board layer.
eq3_profile_layers() {
  case $1 in
    pico32) echo "sdkconfig.defaults;sdkconfig.defaults.esp32" ;;
    esp32psram) echo "sdkconfig.defaults;sdkconfig.defaults.esp32;sdkconfig.defaults.esp32psram" ;;
    tinys3) echo "sdkconfig.defaults;sdkconfig.defaults.esp32s3;sdkconfig.defaults.tinys3" ;;
    pros3)  echo "sdkconfig.defaults;sdkconfig.defaults.esp32s3;sdkconfig.defaults.pros3" ;;
    *) return 1 ;;
  esac
}

# Every layer file a profile names has to exist, or IDF stops the configure with
# "SDKCONFIG_DEFAULTS '<file>' does not exist"; checked here so the message is
# about the profile, not about a CMake error three screens up.
eq3_profile_check() {
  local profile=$1 layers f missing=''
  layers=$(eq3_profile_layers "$profile") || {
    echo "unknown profile '$profile' (known: $(eq3_profiles | tr ' ' ', '))" >&2
    return 1
  }
  IFS=';' read -ra layers <<<"$layers"
  for f in "${layers[@]}"; do
    [ -f "$f" ] || missing="$missing $f"
  done
  if [ -n "$missing" ]; then
    echo "profile '$profile' names layer files that do not exist:$missing" >&2
    return 1
  fi
  return 0
}
