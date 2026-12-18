#pragma once

// Pure helper for HTTP Basic-auth digest comparison (L8). The production server
// passes sodium_memcmp() so an equal-length mismatch does not leak a matching
// prefix through timing; host tests pass a plain comparator to pin the length
// and empty/embedded-NUL edge cases.

#include <cstddef>
#include <string_view>

namespace basicAuth {

using ConstantTimeEqualFn = int (*)(const void *, const void *, size_t);

/**
 * @brief Compare a received header with the expected digest.
 *
 * Lengths are checked first so the constant-time primitive only ever runs on
 * equal-length buffers. An empty expected and received value match.
 */
inline bool authDigestMatches(std::string_view expected, std::string_view received,
                              ConstantTimeEqualFn equal) {
  if (expected.size() != received.size()) {
    return false;
  }
  if (expected.empty()) {
    return true;
  }
  return equal(expected.data(), received.data(), expected.size()) == 0;
}

}  // namespace basicAuth
