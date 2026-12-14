cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# The version the board announces over the air is the app descriptor's version
# field, which ESP-IDF cuts to 31 characters (esp_app_format/CMakeLists.txt).
# Left to IDF it is `git describe --tags --dirty`, and on this tree's long
# feature tags that reads `eqiva-bolt-decide-2026-12-05-35`: the tag's date
# rather than the build's, a commit counter that resets with every tag, and no
# commit hash - the truncation eats it. So stamp the version here instead:
#
#   eqiva-eq3-homekit-<short sha>[-dirty]
#
# 18 + 7 = 25 characters, 31 with the dirty marker: always fits the field,
# always moves with the commit, and names the commit outright. The sha is cut
# to 7 characters so the width is fixed and "-dirty" always has room; 7 are
# unique across every ref in this repo (checked 2026-12-14: 1,237 commits, no
# duplicates), and git's own default abbreviation starts there. A tree without
# git gets no stamp and IDF's fallback answers, as before.
execute_process(
    COMMAND git rev-parse --short=7 HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
    OUTPUT_VARIABLE GIT_COMMIT_HASH
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)

execute_process(
    COMMAND git diff --quiet --ignore-submodules HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
    ERROR_QUIET
    RESULT_VARIABLE GIT_DIRTY_CHECK
)

if(GIT_COMMIT_HASH)
    set(PROJECT_VER "eqiva-eq3-homekit-${GIT_COMMIT_HASH}")
    if(NOT GIT_DIRTY_CHECK STREQUAL "0")
        string(APPEND PROJECT_VER "-dirty")
    endif()
    message(STATUS "firmware version: ${PROJECT_VER}")
endif()
idf_build_set_property(MINIMAL_BUILD ON)
project(HomeKey-ESP32)
idf_build_get_property(IDF_TARGET IDF_TARGET)
if(NOT IDF_TARGET STREQUAL "esp32" AND CONFIG_ARDUINO_USE_USB_JTAG STREQUAL "y")
idf_build_set_property(COMPILE_OPTIONS "-DARDUINO_USB_CDC_ON_BOOT" APPEND)
idf_build_set_property(COMPILE_OPTIONS "-DARDUINO_USB_MODE" APPEND)
endif()
idf_build_set_property(COMPILE_OPTIONS "-DUSE_ESP_IDF_LOG" APPEND)

