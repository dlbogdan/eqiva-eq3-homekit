// Host tests for HttpBodyReader (L7): fixed-length body assembly over arbitrary
// chunk boundaries, bounded timeout retries, no-progress deadline, early close,
// oversized bodies and exact content_len boundaries.

#include "HttpBodyReader.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace httpbody;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(x) do { \
  ++g_checks; \
  if (!(x)) { \
    ++g_failures; \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
  } \
} while (0)

struct Step {
  enum class Kind { Bytes, Timeout, Close, Error, Oversize } kind = Kind::Close;
  std::string bytes;

  static Step chunk(std::string b) {
    Step s;
    s.kind = Kind::Bytes;
    s.bytes = std::move(b);
    return s;
  }
  static Step timeout() {
    Step s;
    s.kind = Kind::Timeout;
    return s;
  }
  static Step close() {
    Step s;
    s.kind = Kind::Close;
    return s;
  }
  static Step error() {
    Step s;
    s.kind = Kind::Error;
    return s;
  }
  static Step oversize() {
    Step s;
    s.kind = Kind::Oversize;
    return s;
  }
};

struct ScriptedRecv {
  std::vector<Step> steps;
  size_t next = 0;
  int calls = 0;
  size_t lastRequested = 0;

  RecvOutcome operator()(char *out, size_t maxLen) {
    ++calls;
    lastRequested = maxLen;
    if (next >= steps.size()) {
      return {0, false};
    }
    const Step &step = steps[next++];
    switch (step.kind) {
      case Step::Kind::Bytes: {
        const size_t n = std::min(step.bytes.size(), maxLen);
        if (n > 0) {
          std::memcpy(out, step.bytes.data(), n);
        }
        return {static_cast<int>(n), false};
      }
      case Step::Kind::Timeout:
        return {0, true};
      case Step::Kind::Close:
        return {0, false};
      case Step::Kind::Error:
        return {-1, false};
      case Step::Kind::Oversize:
        return {static_cast<int>(maxLen + 1), false};
    }
    return {-1, false};
  }
};

void testOneByteChunksAndTerminator() {
  const std::string expected = "{\"action\":\"status\",\"split\":true}";
  std::vector<Step> steps;
  for (char c : expected) {
    steps.push_back(Step::chunk(std::string(1, c)));
  }
  ScriptedRecv recv{std::move(steps)};
  uint64_t clock = 0;
  char out[64];
  std::memset(out, 'X', sizeof(out));
  const ReadResult result =
      readFixedLength(expected.size(), sizeof(out) - 1, out, recv,
                      [&] { return clock; },
                      {.maxConsecutiveTimeouts = 3, .deadlineMs = 15000});
  CHECK(result.error == ReadError::None);
  CHECK(result.bytesRead == expected.size());
  CHECK(result.timeouts == 0);
  CHECK(recv.calls == static_cast<int>(expected.size()));
  CHECK(recv.lastRequested == 1);
  CHECK(std::memcmp(out, expected.data(), expected.size()) == 0);
  CHECK(out[expected.size()] == '\0');
}

void testRandomChunksExactBody() {
  const std::string expected =
      "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
  std::vector<Step> steps;
  uint32_t rng = 0x12345678u;
  size_t pos = 0;
  while (pos < expected.size()) {
    rng = rng * 1664525u + 1013904223u;
    const size_t take = std::min<size_t>(1 + (rng % 7), expected.size() - pos);
    steps.push_back(Step::chunk(expected.substr(pos, take)));
    pos += take;
  }
  ScriptedRecv recv{std::move(steps)};
  uint64_t clock = 0;
  char out[128];
  std::memset(out, 'X', sizeof(out));
  const ReadResult result =
      readFixedLength(expected.size(), sizeof(out) - 1, out, recv,
                      [&] { return clock; });
  CHECK(result.error == ReadError::None);
  CHECK(result.bytesRead == expected.size());
  CHECK(recv.calls > 1);
  CHECK(std::memcmp(out, expected.data(), expected.size()) == 0);
  CHECK(out[expected.size()] == '\0');
}

void testExactContentLengthBoundary() {
  char out[9];
  std::memset(out, 'X', sizeof(out));
  ScriptedRecv exact{std::vector<Step>{Step::chunk("12345678")}};
  uint64_t clock = 0;
  const ReadResult ok =
      readFixedLength(8, 8, out, exact, [&] { return clock; });
  CHECK(ok.error == ReadError::None);
  CHECK(ok.bytesRead == 8);
  CHECK(exact.calls == 1);
  CHECK(exact.lastRequested == 8);
  CHECK(std::strcmp(out, "12345678") == 0);
  CHECK(out[8] == '\0');

  // One byte over the limit is rejected before any receive call and leaves the
  // output untouched.
  std::memset(out, 'X', sizeof(out));
  ScriptedRecv tooLarge{std::vector<Step>{Step::chunk("123456789")}};
  const ReadResult rejected =
      readFixedLength(9, 8, out, tooLarge, [&] { return clock; });
  CHECK(rejected.error == ReadError::TooLarge);
  CHECK(rejected.bytesRead == 0);
  CHECK(tooLarge.calls == 0);
  CHECK(out[0] == 'X');
  CHECK(out[8] == 'X');

  // A zero-capacity body accepts only content_len == 0.
  char empty[1] = {'X'};
  ScriptedRecv none;
  const ReadResult zero =
      readFixedLength(0, 0, empty, none, [&] { return clock; });
  CHECK(zero.error == ReadError::None);
  CHECK(none.calls == 0);
  CHECK(empty[0] == '\0');
  const ReadResult one =
      readFixedLength(1, 0, empty, none, [&] { return clock; });
  CHECK(one.error == ReadError::TooLarge);
  CHECK(none.calls == 0);
}

void testZeroLengthBody() {
  char out[4] = {'x', 'x', 'x', 'x'};
  ScriptedRecv recv;
  uint64_t clock = 0;
  const ReadResult result =
      readFixedLength(0, sizeof(out) - 1, out, recv, [&] { return clock; });
  CHECK(result.error == ReadError::None);
  CHECK(result.bytesRead == 0);
  CHECK(result.timeouts == 0);
  CHECK(recv.calls == 0);
  CHECK(out[0] == '\0');

  // Null output is accepted for an empty body, rejected for a non-empty one.
  const ReadResult emptyNull =
      readFixedLength(0, 0, nullptr, recv, [&] { return clock; });
  CHECK(emptyNull.error == ReadError::None);
  const ReadResult nonEmptyNull =
      readFixedLength(1, 4, nullptr, recv, [&] { return clock; });
  CHECK(nonEmptyNull.error == ReadError::RecvFailed);
  CHECK(recv.calls == 0);
}

void testTimeoutRetryThenSuccess() {
  ScriptedRecv recv{std::vector<Step>{
      Step::timeout(), Step::timeout(), Step::chunk("ab"), Step::chunk("cd")}};
  uint64_t clock = 0;
  char out[8];
  const ReadResult result =
      readFixedLength(4, 7, out, recv, [&] { return clock; },
                      {.maxConsecutiveTimeouts = 3, .deadlineMs = 15000});
  CHECK(result.error == ReadError::None);
  CHECK(result.bytesRead == 4);
  CHECK(result.timeouts == 2);
  CHECK(recv.calls == 4);
  CHECK(std::strcmp(out, "abcd") == 0);
  CHECK(recv.lastRequested == 2);
}

void testTimeoutAbortAfterConsecutiveLimit() {
  ScriptedRecv recv{std::vector<Step>{
      Step::timeout(), Step::timeout(), Step::chunk("never")}};
  uint64_t clock = 0;
  char out[8];
  const ReadResult result =
      readFixedLength(4, 7, out, recv, [&] { return clock; },
                      {.maxConsecutiveTimeouts = 2, .deadlineMs = 15000});
  CHECK(result.error == ReadError::Timeout);
  CHECK(result.bytesRead == 0);
  CHECK(result.timeouts == 2);
  CHECK(recv.calls == 2);

  // The limit counts timeouts after partial progress too, and reports the
  // partial byte count.
  ScriptedRecv partial{std::vector<Step>{
      Step::chunk("abc"), Step::timeout(), Step::timeout(), Step::chunk("def")}};
  std::memset(out, 'X', sizeof(out));
  const ReadResult partialResult =
      readFixedLength(6, 7, out, partial, [&] { return clock; },
                      {.maxConsecutiveTimeouts = 2, .deadlineMs = 15000});
  CHECK(partialResult.error == ReadError::Timeout);
  CHECK(partialResult.bytesRead == 3);
  CHECK(partialResult.timeouts == 2);
  CHECK(partial.calls == 3);
  CHECK(std::memcmp(out, "abc", 3) == 0);
}

void testProgressResetsTimeoutBudget() {
  ScriptedRecv recv{std::vector<Step>{
      Step::timeout(), Step::chunk("a"), Step::timeout(), Step::chunk("bcd")}};
  uint64_t clock = 0;
  char out[8];
  const ReadResult result =
      readFixedLength(4, 7, out, recv, [&] { return clock; },
                      {.maxConsecutiveTimeouts = 2, .deadlineMs = 15000});
  CHECK(result.error == ReadError::None);
  CHECK(result.bytesRead == 4);
  CHECK(result.timeouts == 2);
  CHECK(recv.calls == 4);
  CHECK(std::strcmp(out, "abcd") == 0);
}

void testNoProgressDeadline() {
  uint64_t clock = 0;
  int calls = 0;
  auto recv = [&](char *, size_t) -> RecvOutcome {
    ++calls;
    if (calls == 1) {
      clock = 60;
      return {0, true};
    }
    if (calls == 2) {
      clock = 120;
      return {0, true};
    }
    return {0, true};
  };
  char out[8];
  const ReadResult result =
      readFixedLength(4, 7, out, recv, [&] { return clock; },
                      {.maxConsecutiveTimeouts = 10, .deadlineMs = 100});
  CHECK(result.error == ReadError::Deadline);
  CHECK(result.bytesRead == 0);
  CHECK(result.timeouts == 2);
  CHECK(calls == 2);

  // Exactly at the deadline is aborted too.
  clock = 0;
  calls = 0;
  auto exactRecv = [&](char *, size_t) -> RecvOutcome {
    ++calls;
    clock = 100;
    return {0, true};
  };
  const ReadResult exact =
      readFixedLength(4, 7, out, exactRecv, [&] { return clock; },
                      {.maxConsecutiveTimeouts = 10, .deadlineMs = 100});
  CHECK(exact.error == ReadError::Deadline);
  CHECK(exact.timeouts == 1);
  CHECK(calls == 1);

  // Progress restarts the no-progress clock: a quiet gap below the deadline
  // after each delivered chunk must not abort a live body.
  clock = 0;
  calls = 0;
  auto progressRecv = [&](char *buf, size_t) -> RecvOutcome {
    ++calls;
    if (calls == 1) {
      clock = 90;
      std::memcpy(buf, "ab", 2);
      return {2, false};
    }
    if (calls == 2) {
      clock = 120;
      return {0, true};
    }
    clock = 150;
    std::memcpy(buf, "cd", 2);
    return {2, false};
  };
  std::memset(out, 'X', sizeof(out));
  const ReadResult live =
      readFixedLength(4, 7, out, progressRecv, [&] { return clock; },
                      {.maxConsecutiveTimeouts = 10, .deadlineMs = 100});
  CHECK(live.error == ReadError::None);
  CHECK(live.bytesRead == 4);
  CHECK(live.timeouts == 1);
  CHECK(calls == 3);
  CHECK(std::strcmp(out, "abcd") == 0);
}

void testEarlyCloseAndReceiveFailure() {
  uint64_t clock = 0;
  char out[8];

  ScriptedRecv closed{std::vector<Step>{
      Step::chunk("ab"), Step::close(), Step::chunk("cde")}};
  const ReadResult early =
      readFixedLength(5, 7, out, closed, [&] { return clock; });
  CHECK(early.error == ReadError::EarlyClose);
  CHECK(early.bytesRead == 2);
  CHECK(closed.calls == 2);
  CHECK(std::memcmp(out, "ab", 2) == 0);

  ScriptedRecv errored{std::vector<Step>{Step::error()}};
  const ReadResult fail =
      readFixedLength(5, 7, out, errored, [&] { return clock; });
  CHECK(fail.error == ReadError::RecvFailed);
  CHECK(fail.bytesRead == 0);
  CHECK(errored.calls == 1);

  // A callback returning more bytes than asked for is treated as failure
  // rather than overflowing the output buffer.
  ScriptedRecv oversize{std::vector<Step>{Step::oversize()}};
  const ReadResult bad =
      readFixedLength(5, 7, out, oversize, [&] { return clock; });
  CHECK(bad.error == ReadError::RecvFailed);
  CHECK(bad.bytesRead == 0);
  CHECK(oversize.calls == 1);
}

void testErrorTexts() {
  CHECK(std::strlen(errorText(ReadError::None)) == 0);
  CHECK(std::strlen(errorText(ReadError::TooLarge)) > 0);
  CHECK(std::strlen(errorText(ReadError::Timeout)) > 0);
  CHECK(std::strlen(errorText(ReadError::Deadline)) > 0);
  CHECK(std::strlen(errorText(ReadError::EarlyClose)) > 0);
  CHECK(std::strlen(errorText(ReadError::RecvFailed)) > 0);
}

}  // namespace

int main() {
  testOneByteChunksAndTerminator();
  testRandomChunksExactBody();
  testExactContentLengthBoundary();
  testZeroLengthBody();
  testTimeoutRetryThenSuccess();
  testTimeoutAbortAfterConsecutiveLimit();
  testProgressResetsTimeoutBudget();
  testNoProgressDeadline();
  testEarlyCloseAndReceiveFailure();
  testErrorTexts();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
