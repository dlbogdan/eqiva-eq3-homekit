// Host unit tests for Basic-auth digest matching (L8): equal-length values go
// through exactly one constant-time compare; different lengths are rejected
// before the compare; empty and embedded-NUL values are handled as byte strings.

#include "BasicAuth.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace {

int g_checks = 0;
int g_failures = 0;
int g_compare_calls = 0;
int g_last_len = -1;

#define CHECK(x) do { \
  ++g_checks; \
  if (!(x)) { \
    ++g_failures; \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
  } \
} while (0)

int countingCompare(const void *a, const void *b, size_t n) {
  ++g_compare_calls;
  g_last_len = static_cast<int>(n);
  return std::memcmp(a, b, n);
}

void resetCalls() {
  g_compare_calls = 0;
  g_last_len = -1;
}

void testEqualAndDifferent() {
  resetCalls();
  CHECK(basicAuth::authDigestMatches("Basic abc", "Basic abc", &countingCompare));
  CHECK(g_compare_calls == 1);
  CHECK(g_last_len == 9);

  resetCalls();
  CHECK(!basicAuth::authDigestMatches("Basic abc", "Basic abd", &countingCompare));
  CHECK(g_compare_calls == 1);

  // Different at the first byte too: still exactly one compare.
  resetCalls();
  CHECK(!basicAuth::authDigestMatches("Basic abc", "basic abc", &countingCompare));
  CHECK(g_compare_calls == 1);
}

void testLengthMismatchSkipsCompare() {
  resetCalls();
  CHECK(!basicAuth::authDigestMatches("Basic abc", "Basic ab", &countingCompare));
  CHECK(g_compare_calls == 0);

  resetCalls();
  CHECK(!basicAuth::authDigestMatches("Basic abc", "Basic abcd", &countingCompare));
  CHECK(g_compare_calls == 0);

  // Prefix case specifically named by the review.
  resetCalls();
  CHECK(!basicAuth::authDigestMatches("Basic abc", "Basic abcX", &countingCompare));
  CHECK(g_compare_calls == 0);
}

void testEmptyAndEmbeddedNul() {
  resetCalls();
  CHECK(basicAuth::authDigestMatches("", "", &countingCompare));
  CHECK(g_compare_calls == 0);

  resetCalls();
  CHECK(!basicAuth::authDigestMatches("", "Basic ", &countingCompare));
  CHECK(g_compare_calls == 0);

  resetCalls();
  CHECK(!basicAuth::authDigestMatches("Basic ", "", &countingCompare));
  CHECK(g_compare_calls == 0);

  const std::string withNulA("Basic ab\0cd", 11);
  const std::string withNulB("Basic ab\0ce", 11);
  const std::string truncA("Basic ab", 8);
  // std::string_view with explicit length includes bytes after the NUL.
  CHECK(basicAuth::authDigestMatches(std::string_view(withNulA.data(), withNulA.size()),
                                     std::string_view(withNulA.data(), withNulA.size()),
                                     &countingCompare));
  CHECK(!basicAuth::authDigestMatches(std::string_view(withNulA.data(), withNulA.size()),
                                      std::string_view(withNulB.data(), withNulB.size()),
                                      &countingCompare));
  // A view that stops at the NUL has a different length and is rejected before compare.
  resetCalls();
  CHECK(!basicAuth::authDigestMatches(std::string_view(withNulA.data(), withNulA.size()),
                                      std::string_view(truncA.data(), truncA.size()),
                                      &countingCompare));
  CHECK(g_compare_calls == 0);
}

}  // namespace

int main() {
  testEqualAndDifferent();
  testLengthMismatchSkipsCompare();
  testEmptyAndEmbeddedNul();
  std::printf("basic_auth_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
