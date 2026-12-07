# Host-side verification of the EQIVA protocol layer.
#
# The same sources the firmware builds are compiled here and checked against
# vectors generated from the keyble reference implementation, so a protocol
# regression shows up without hardware.
#
#   cmake -S test/host -B build-host && cmake --build build-host && ./build-host/eqiva_host_tests

cmake_minimum_required(VERSION 3.20)
project(eqiva_host_tests CXX)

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

# HapOut byte-equivalence, standalone (no mbedTLS, no firmware sources): guards the
# size cut that removed std::ostream/std::streambuf from HomeSpan's output object.
# See the header of the file for what it does and does not prove.
add_executable(hapbuf_equiv ${CMAKE_CURRENT_SOURCE_DIR}/src/hapbuf_equiv.cpp)
target_compile_options(hapbuf_equiv PRIVATE -Wall -Wextra)
add_test(NAME hapbuf_equiv COMMAND hapbuf_equiv)
