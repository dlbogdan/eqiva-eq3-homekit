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

# Link-time optimization for the application-owned components only. IDF,
# precompiled radio libraries and components with custom linker placement
# (panic_box, NVS early init) are deliberately left out: LTO renames/merges
# sections and would defeat their linker-script and --wrap hooks. fmt is a
# dependency target rather than an IDF component, hence the separate entry.
#
# This is the same flag set as managed_components/espressif__cmake_utilities'
# cu_gcc_lto_set(), applied directly: its check_ipo_supported() try_compile runs
# with IDF's relative @/cxxflags response file and fails to resolve it, even
# though the toolchain itself supports -flto (verified directly with gcc).
if(CONFIG_CU_GCC_LTO_ENABLE)
    set(EQIVA_LTO_COMPILE_OPTIONS
        "-flto=auto"
        "-ffat-lto-objects"
        "-flto-compression-level=9")
    set(EQIVA_LTO_LINK_OPTIONS
        "-flto"
        "-fuse-linker-plugin"
        "-ffat-lto-objects"
        "-flto-partition=max")

    foreach(component IN ITEMS
            main
            DigitalDoorKey
            HomeSpan
            dns_server
            eqiva
            eqiva_ble
            loggable
            loggable_espidf
            pn532_cxx
            pn532_hal
            pn7160)
        idf_component_get_property(component_lib ${component} COMPONENT_LIB)
        if(NOT component_lib)
            message(FATAL_ERROR "LTO: no component library for '${component}'")
        endif()
        target_compile_options(${component_lib} PRIVATE ${EQIVA_LTO_COMPILE_OPTIONS})
    endforeach()
    target_compile_options(fmt PRIVATE ${EQIVA_LTO_COMPILE_OPTIONS})

    # Archives need the LTO plugin-aware wrappers for fat LTO objects.
    if(CMAKE_C_COMPILER_AR)
        set(CMAKE_AR "${CMAKE_C_COMPILER_AR}")
        string(REPLACE "gcc-ar" "gcc-ranlib" _eqiva_lto_ranlib "${CMAKE_C_COMPILER_AR}")
        if(EXISTS "${_eqiva_lto_ranlib}")
            set(CMAKE_RANLIB "${_eqiva_lto_ranlib}")
        endif()
    endif()
    target_link_libraries(${project_elf} PRIVATE ${EQIVA_LTO_LINK_OPTIONS})
endif()
idf_build_get_property(IDF_TARGET IDF_TARGET)
if(NOT IDF_TARGET STREQUAL "esp32" AND CONFIG_ARDUINO_USE_USB_JTAG STREQUAL "y")
idf_build_set_property(COMPILE_OPTIONS "-DARDUINO_USB_CDC_ON_BOOT" APPEND)
idf_build_set_property(COMPILE_OPTIONS "-DARDUINO_USB_MODE" APPEND)
endif()
idf_build_set_property(COMPILE_OPTIONS "-DUSE_ESP_IDF_LOG" APPEND)

