# Host-side verification of the EQIVA protocol layer.
#
# The same sources the firmware builds are compiled here and checked against
# vectors generated from the keyble reference implementation, so a protocol
# regression shows up without hardware.
#
#   cmake -S test/host -B build-host && cmake --build build-host && ./build-host/eqiva_host_tests

cmake_minimum_required(VERSION 3.20)
project(eqiva_host_tests C CXX)

option(EQIVA_HOST_TSAN "Build the threaded host tests with ThreadSanitizer" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_path(MBEDTLS_INCLUDE_DIR mbedtls/aes.h
  HINTS /opt/homebrew/opt/mbedtls@3/include /usr/local/opt/mbedtls@3/include /usr/include)
find_library(MBEDCRYPTO_LIBRARY NAMES mbedcrypto
  HINTS /opt/homebrew/opt/mbedtls@3/lib /usr/local/opt/mbedtls@3/lib /usr/lib)
if (NOT MBEDTLS_INCLUDE_DIR OR NOT MBEDCRYPTO_LIBRARY)
  message(FATAL_ERROR "mbedTLS not found; install it (brew install mbedtls@3) to run the host tests")
endif()

set(EQIVA_SOURCES
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/eqiva/src/types.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/eqiva/src/crypto.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/eqiva/src/framing.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/eqiva/src/message.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/eqiva/src/key_card.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/eqiva/src/session.cpp)

add_library(eqiva_core STATIC ${EQIVA_SOURCES})
target_include_directories(eqiva_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../../components/eqiva/include)
target_include_directories(eqiva_core PRIVATE ${MBEDTLS_INCLUDE_DIR})
target_link_libraries(eqiva_core PUBLIC ${MBEDCRYPTO_LIBRARY})
target_compile_options(eqiva_core PRIVATE -Wall -Wextra -Werror)

add_custom_command(
  COMMAND node ${CMAKE_CURRENT_SOURCE_DIR}/gen_vectors.mjs ${CMAKE_CURRENT_BINARY_DIR}/vectors.hpp
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/vectors.hpp
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_vectors.mjs
  COMMENT "Generating protocol vectors from the keyble reference")

add_executable(eqiva_host_tests ${CMAKE_CURRENT_SOURCE_DIR}/src/tests.cpp ${CMAKE_CURRENT_BINARY_DIR}/vectors.hpp)
target_include_directories(eqiva_host_tests PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
# For SetupFinish.hpp: the one firmware decision that is decided in a header so it can
# be checked here as well as in the firmware.
target_include_directories(eqiva_host_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_link_libraries(eqiva_host_tests PRIVATE eqiva_core)
target_compile_options(eqiva_host_tests PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME eqiva_host_tests COMMAND eqiva_host_tests)

# Crypto failure propagation (L3): inject AES block failures on a dedicated
# build so computeAuthenticationValue/cryptData report failure and Session
# refuses to send/accept zero output.
add_executable(eqiva_crypto_failure_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/crypto_failure_test.cpp
  ${EQIVA_SOURCES})
target_include_directories(eqiva_crypto_failure_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/eqiva/include
  ${MBEDTLS_INCLUDE_DIR})
target_link_libraries(eqiva_crypto_failure_test PRIVATE ${MBEDCRYPTO_LIBRARY})
target_compile_definitions(eqiva_crypto_failure_test PRIVATE EQIVA_CRYPTO_TEST_HOOK=1)
target_compile_options(eqiva_crypto_failure_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME eqiva_crypto_failure_test COMMAND eqiva_crypto_failure_test)

# Event payload packer (L12): 0/1/256/257-byte boundaries and reject-not-truncate.
add_executable(app_event_payload_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/app_event_payload_test.cpp)
target_include_directories(app_event_payload_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/fake_idf
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(app_event_payload_test PRIVATE -Wall -Wextra)
add_test(NAME app_event_payload_test COMMAND app_event_payload_test)

# Bounded HomeKey profile-step loop (L13): normal Done/Failed, stuck profile
# stopped at the cap and failure control-flow cleanup.
add_executable(eqiva_flow_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/eqiva_flow_test.cpp)
target_include_directories(eqiva_flow_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/DigitalDoorKey/include)
target_compile_options(eqiva_flow_test PRIVATE -Wall -Wextra)
add_test(NAME eqiva_flow_test COMMAND eqiva_flow_test)

# Bounded keypad code buffer (L10): cap/ignore/submit/clear tables.
add_executable(keypad_entry_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/keypad_entry_test.cpp)
target_include_directories(keypad_entry_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(keypad_entry_test PRIVATE -Wall -Wextra)
add_test(NAME keypad_entry_test COMMAND keypad_entry_test)

# Hardware policy table (L9 GPIO masks).
add_executable(hardware_policy_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/hardware_policy_test.cpp)
target_include_directories(hardware_policy_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(hardware_policy_test PRIVATE -Wall -Wextra)
add_test(NAME hardware_policy_test COMMAND hardware_policy_test)

# BLE transmit-power snapping and per-chip level tables.
add_executable(ble_tx_power_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ble_tx_power_test.cpp)
target_include_directories(ble_tx_power_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(ble_tx_power_test PRIVATE -Wall -Wextra)
add_test(NAME ble_tx_power_test COMMAND ble_tx_power_test)

# Unified device name sanitization and MQTT default-identity rename helpers.
add_executable(device_name_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/device_name_test.cpp)
target_include_directories(device_name_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(device_name_test PRIVATE -Wall -Wextra)
add_test(NAME device_name_test COMMAND device_name_test)

# Basic-auth digest matching (L8): length check then constant-time compare.
add_executable(basic_auth_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/basic_auth_test.cpp)
target_include_directories(basic_auth_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(basic_auth_test PRIVATE -Wall -Wextra)
add_test(NAME basic_auth_test COMMAND basic_auth_test)

# Bounded HTTP body reader policy (L7): chunked assembly, timeout retries,
# no-progress deadline, early close and size boundaries.
add_executable(http_body_reader_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/http_body_reader_test.cpp)
target_include_directories(http_body_reader_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(http_body_reader_test PRIVATE -Wall -Wextra)
add_test(NAME http_body_reader_test COMMAND http_body_reader_test)

# OTA streaming deadline policy (L1): partial reads with retried timeouts,
# abort after consecutive timeouts or the no-progress deadline, progress resets
# both budgets, write/close/error paths.
add_executable(ota_deadline_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ota_deadline_test.cpp)
target_include_directories(ota_deadline_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(ota_deadline_test PRIVATE -Wall -Wextra)
add_test(NAME ota_deadline_test COMMAND ota_deadline_test)

# Async HTTP task-launch failure ownership (L16): error goes to the request
# copy and complete is called exactly once after the response is sent.
add_executable(async_http_request_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/async_http_request_test.cpp)
target_include_directories(async_http_request_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(async_http_request_test PRIVATE -Wall -Wextra)
add_test(NAME async_http_request_test COMMAND async_http_request_test)

find_package(Threads REQUIRED)

# Pure pairing policy + PairGate tests (M8).
add_executable(eqiva_pairing_policy_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/eqiva_pairing_policy_test.cpp)
target_include_directories(eqiva_pairing_policy_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_link_libraries(eqiva_pairing_policy_test PRIVATE eqiva_core Threads::Threads)
target_compile_options(eqiva_pairing_policy_test PRIVATE -Wall -Wextra)
add_test(NAME eqiva_pairing_policy_test COMMAND eqiva_pairing_policy_test)

# Pure access-code table tests (M5/M9): validation, update ignore-self,
# persistence failure rollback, purge ordering and ID allocation.
add_executable(access_code_table_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/access_code_table_test.cpp)
target_include_directories(access_code_table_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_compile_options(access_code_table_test PRIVATE -Wall -Wextra)
add_test(NAME access_code_table_test COMMAND access_code_table_test)

# AccessCodeTable concurrency under TSan (M9). The regular target always runs;
# the sanitized one is added when EQIVA_HOST_TSAN=ON.
function(add_access_code_concurrency_test target)
  add_executable(${target}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/access_code_concurrency_test.cpp)
  target_include_directories(${target} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
  target_link_libraries(${target} PRIVATE Threads::Threads)
  target_compile_options(${target} PRIVATE -Wall -Wextra ${ARGN})
  if(ARGN)
    target_link_options(${target} PRIVATE ${ARGN})
  endif()
  add_test(NAME ${target} COMMAND ${target})
endfunction()

add_access_code_concurrency_test(access_code_concurrency_test)
if(EQIVA_HOST_TSAN)
  add_access_code_concurrency_test(access_code_concurrency_tsan_test -fsanitize=thread)
endif()

# MQTT status holder concurrency (M4): atomic connected flag, copy-on-read
# error strings and serialized last-state-payload publishes.
function(add_mqtt_status_state_test target)
  add_executable(${target}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/mqtt_status_state_test.cpp)
  target_include_directories(${target} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
  target_link_libraries(${target} PRIVATE Threads::Threads)
  target_compile_options(${target} PRIVATE -Wall -Wextra ${ARGN})
  if(ARGN)
    target_link_options(${target} PRIVATE ${ARGN})
  endif()
  add_test(NAME ${target} COMMAND ${target})
endfunction()

add_mqtt_status_state_test(mqtt_status_state_test)
if(EQIVA_HOST_TSAN)
  add_mqtt_status_state_test(mqtt_status_state_tsan_test -fsanitize=thread)
endif()

# Config snapshot / apply-persist-commit-publish ordering (L17): copies are
# isolated, failed saves publish nothing, and concurrent readers never see a
# torn config; the sanitized target is added when EQIVA_HOST_TSAN=ON.
function(add_config_snapshot_test target)
  add_executable(${target}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/config_snapshot_test.cpp)
  target_include_directories(${target} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
  target_link_libraries(${target} PRIVATE Threads::Threads)
  target_compile_options(${target} PRIVATE -Wall -Wextra ${ARGN})
  if(ARGN)
    target_link_options(${target} PRIVATE ${ARGN})
  endif()
  add_test(NAME ${target} COMMAND ${target})
endfunction()

add_config_snapshot_test(config_snapshot_test)
if(EQIVA_HOST_TSAN)
  add_config_snapshot_test(config_snapshot_tsan_test -fsanitize=thread)
endif()

# HapOut byte-equivalence, standalone (no mbedTLS, no firmware sources): guards the
# size cut that removed std::ostream/std::streambuf from HomeSpan's output object.
# See the header of the file for what it does and does not prove.
add_executable(hapbuf_equiv ${CMAKE_CURRENT_SOURCE_DIR}/src/hapbuf_equiv.cpp)
target_compile_options(hapbuf_equiv PRIVATE -Wall -Wextra)
add_test(NAME hapbuf_equiv COMMAND hapbuf_equiv)

# Keypad GPIO lease ownership, compiled with small fake IDF headers. Guards M7:
# leases stay with the keypad until end() and roll back on failure.
add_executable(keypad_lease_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/keypad_lease_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/KeypadManager.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/GPIOAllocator.cpp)
# fake_idf first: supplies driver/esp headers and config defaults, while the
# compiler still resolves quoted includes inside main/include from that directory.
target_include_directories(keypad_lease_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/fake_idf
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
# GPIOAllocator uses std::expected (C++23 in GCC 13) and its restricted/strapping
# pin tables need a target branch; S3 leaves the test pins (4-7) free.
set_target_properties(keypad_lease_test PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON)
target_compile_definitions(keypad_lease_test PRIVATE CONFIG_IDF_TARGET_ESP32S3)
target_compile_options(keypad_lease_test PRIVATE -Wall -Wextra)
add_test(NAME keypad_lease_test COMMAND keypad_lease_test)

# Credential store locking/snapshot tests (M2/M3). Builds the real
# ReaderDataManager.cpp against the fake in-memory NVS in fake_idf/nvs.h and
# the vendored msgpack-c sources.
set(MSGPACK_C_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../components/msgpack-c/upstream)
include(TestBigEndian)
test_big_endian(MSGPACK_BIG_ENDIAN)
if(MSGPACK_BIG_ENDIAN)
  set(MSGPACK_ENDIAN_BIG_BYTE 1)
  set(MSGPACK_ENDIAN_LITTLE_BYTE 0)
else()
  set(MSGPACK_ENDIAN_BIG_BYTE 0)
  set(MSGPACK_ENDIAN_LITTLE_BYTE 1)
endif()
set(MSGPACK_GEN_INCLUDE ${CMAKE_CURRENT_BINARY_DIR}/msgpack_include)
file(MAKE_DIRECTORY ${MSGPACK_GEN_INCLUDE}/msgpack)
configure_file(${MSGPACK_C_DIR}/cmake/sysdep.h.in
  ${MSGPACK_GEN_INCLUDE}/msgpack/sysdep.h @ONLY)
configure_file(${MSGPACK_C_DIR}/cmake/pack_template.h.in
  ${MSGPACK_GEN_INCLUDE}/msgpack/pack_template.h @ONLY)
add_library(msgpack_c STATIC
  ${MSGPACK_C_DIR}/src/objectc.c
  ${MSGPACK_C_DIR}/src/unpack.c
  ${MSGPACK_C_DIR}/src/version.c
  ${MSGPACK_C_DIR}/src/vrefbuffer.c
  ${MSGPACK_C_DIR}/src/zone.c)
target_include_directories(msgpack_c PUBLIC
  ${MSGPACK_GEN_INCLUDE}
  ${MSGPACK_GEN_INCLUDE}/msgpack
  ${MSGPACK_C_DIR}/include)
target_compile_definitions(msgpack_c PUBLIC
  MSGPACK_ZONE_CHUNK_SIZE=1024
  MSGPACK_SBUFFER_INIT_SIZE=256)

# Pure msgpack decoder tests for persisted access codes (L11): malformed
# union fields / entries / truncated blobs, bounds and valid round-trip.
add_executable(access_code_codec_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/access_code_codec_test.cpp)
target_include_directories(access_code_codec_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_link_libraries(access_code_codec_test PRIVATE msgpack_c)
target_compile_options(access_code_codec_test PRIVATE -Wall -Wextra)
add_test(NAME access_code_codec_test COMMAND access_code_codec_test)

# TLV8 response + fake-NVS persistence tests for the real AccessCodeManager.cpp
# (M5/M9), using HomeSpan's TLV8.cpp with the minimal fake Arduino.h.
add_executable(access_code_manager_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/access_code_manager_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/AccessCodeManager.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/HomeSpan/upstream/src/TLV8.cpp)
target_include_directories(access_code_manager_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/fake_idf
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include
  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/HomeSpan/upstream/src)
target_link_libraries(access_code_manager_test PRIVATE msgpack_c)
target_compile_options(access_code_manager_test PRIVATE -Wall -Wextra)
add_test(NAME access_code_manager_test COMMAND access_code_manager_test)

function(add_credential_store_test target)
  add_executable(${target}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/credential_store_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../main/ReaderDataManager.cpp)
  target_include_directories(${target} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/fake_idf
    ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components/DigitalDoorKey/include)
  target_link_libraries(${target} PRIVATE msgpack_c)
  target_compile_options(${target} PRIVATE -Wall -Wextra ${ARGN})
  if(ARGN)
    target_link_options(${target} PRIVATE ${ARGN})
  endif()
  add_test(NAME ${target} COMMAND ${target})
endfunction()

add_credential_store_test(credential_store_test)
if(EQIVA_HOST_TSAN)
  add_credential_store_test(credential_store_tsan_test -fsanitize=thread)
endif()

# EqivaStore fake-NVS fault-injection tests (L5): every stage/commit/discard/
# remove/saveSettings boundary is failed in turn and checked after a simulated
# reboot. Uses the same tiny fake IDF headers as the credential/keypad tests.
add_executable(eqiva_store_test
  ${CMAKE_CURRENT_SOURCE_DIR}/src/eqiva_store_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/EqivaStore.cpp)
target_include_directories(eqiva_store_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/fake_idf
  ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
target_link_libraries(eqiva_store_test PRIVATE eqiva_core)
target_compile_options(eqiva_store_test PRIVATE -Wall -Wextra)
add_test(NAME eqiva_store_test COMMAND eqiva_store_test)

# EqivaController diagnostics snapshot holder concurrency (L18): related
# fields update atomically, readers copy coherent snapshots, and the worker's
# registered read never races refreshSnapshotRecord(). Sanitized target added
# when EQIVA_HOST_TSAN=ON.
function(add_eqiva_snapshot_test target)
  add_executable(${target}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/eqiva_snapshot_test.cpp)
  target_include_directories(${target} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../main/include)
  target_link_libraries(${target} PRIVATE Threads::Threads)
  target_compile_options(${target} PRIVATE -Wall -Wextra ${ARGN})
  if(ARGN)
    target_link_options(${target} PRIVATE ${ARGN})
  endif()
  add_test(NAME ${target} COMMAND ${target})
endfunction()

add_eqiva_snapshot_test(eqiva_snapshot_test)
if(EQIVA_HOST_TSAN)
  add_eqiva_snapshot_test(eqiva_snapshot_tsan_test -fsanitize=thread)
endif()

# DNS responder shutdown lifecycle (L2): the transition table that decides when the
# handle may be released, plus two-thread races between a stop caller and the exiting
# responder task. The racing case heap-allocates the handle, so a release the table
# allows too early is a real use-after-free for the sanitized target.
function(add_dns_lifecycle_test target)
  add_executable(${target}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/dns_lifecycle_test.cpp)
  target_include_directories(${target} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components/dns_server/include)
  target_link_libraries(${target} PRIVATE Threads::Threads)
  target_compile_options(${target} PRIVATE -Wall -Wextra ${ARGN})
  if(ARGN)
    target_link_options(${target} PRIVATE ${ARGN})
  endif()
  add_test(NAME ${target} COMMAND ${target})
endfunction()

add_dns_lifecycle_test(dns_lifecycle_test)
if(EQIVA_HOST_TSAN)
  add_dns_lifecycle_test(dns_lifecycle_tsan_test -fsanitize=thread)
endif()
