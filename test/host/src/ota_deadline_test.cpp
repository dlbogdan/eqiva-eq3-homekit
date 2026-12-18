// Host tests for the OTA streaming deadline policy (L1): the OTA receive loop
// consumes chunks as they arrive, retries socket timeouts only a bounded number
// of consecutive times, aborts after the no-progress deadline, resets both
// budgets on progress, and never aborts a normal upload.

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
  uint64_t clockAfter = UINT64_MAX;

  static Step chunk(std::string b, uint64_t clock = UINT64_MAX) {
    Step s;
    s.kind = Kind::Bytes;
    s.bytes = std::move(b);
    s.clockAfter = clock;
    return s;
  }
  static Step timeout(uint64_t clock = UINT64_MAX) {
    Step s;
    s.kind = Kind::Timeout;
    s.clockAfter = clock;
    return s;
  }
  static Step close(uint64_t clock = UINT64_MAX) {
    Step s;
    s.kind = Kind::Close;
    s.clockAfter = clock;
    return s;
  }
  static Step error(uint64_t clock = UINT64_MAX) {
    Step s;
    s.kind = Kind::Error;
    s.clockAfter = clock;
    return s;
  }
  static Step oversize(uint64_t clock = UINT64_MAX) {
    Step s;
    s.kind = Kind::Oversize;
    s.clockAfter = clock;
    return s;
  }
};

struct ScriptedStream {
  std::vector<Step> steps;
  size_t next = 0;
  int calls = 0;
  uint64_t *clock = nullptr;
  std::vector<size_t> requested;
  std::string consumed;
  std::vector<size_t> chunkSizes;

  RecvOutcome operator()(char *out, size_t maxLen) {
    ++calls;
    requested.push_back(maxLen);
    if (next >= steps.size()) {
      return {0, false};
    }
    const Step &step = steps[next++];
    if (step.clockAfter != UINT64_MAX && clock != nullptr) {
      *clock = step.clockAfter;
    }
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

struct StreamRun {
  ReadResult result;
  ScriptedStream script;
  uint64_t clock = 0;
};

StreamRun runStream(size_t contentLength, size_t chunkSize, std::vector<Step> steps,
                    ReadPolicy policy, int failWriteAt = -1) {
  StreamRun run;
  run.script.steps = std::move(steps);
  run.script.clock = &run.clock;
  char buffer[4096];
  int chunkIndex = 0;
  auto onChunk = [&](char *data, size_t len) {
    ++chunkIndex;
    if (failWriteAt > 0 && chunkIndex == failWriteAt) {
      return false;
    }
    run.script.consumed.append(data, len);
    run.script.chunkSizes.push_back(len);
    return true;
  };
  run.result = streamFixedLength(
      contentLength, chunkSize, buffer,
      [&](char *out, size_t maxLen) { return run.script(out, maxLen); },
      onChunk, [&] { return run.clock; }, policy);
  return run;
}

void testNormalUploadNoTimeouts() {
  const ReadPolicy policy{.maxConsecutiveTimeouts = 3, .deadlineMs = 15000};
  StreamRun run = runStream(
      10, 4,
      {Step::chunk("AB"), Step::chunk("CDEF"), Step::chunk("GH", 123),
       Step::chunk("IJ", 456)},
      policy);
  CHECK(run.result.error == ReadError::None);
  CHECK(run.result.bytesRead == 10);
  CHECK(run.result.timeouts == 0);
  CHECK(run.script.calls == 4);
  CHECK(run.script.consumed == "ABCDEFGHIJ");
  CHECK(run.script.chunkSizes == (std::vector<size_t>{2, 4, 2, 2}));
  // The final receive asks only for the remaining two bytes.
  CHECK(run.script.requested == (std::vector<size_t>{4, 4, 4, 2}));
}

void testPartialReadsAndTimeoutRetrySequence() {
  // Two timeouts, progress, three more timeouts: every run stays below the
  // consecutive-timeout limit and every received chunk resets it.
  const ReadPolicy policy{.maxConsecutiveTimeouts = 4, .deadlineMs = 15000};
  StreamRun run = runStream(
      8, 8,
      {Step::chunk("ab", 100), Step::timeout(200), Step::timeout(300),
       Step::chunk("cde", 400), Step::timeout(500), Step::timeout(600),
       Step::timeout(700), Step::chunk("fgh", 800)},
      policy);
  CHECK(run.result.error == ReadError::None);
  CHECK(run.result.bytesRead == 8);
  CHECK(run.result.timeouts == 5);
  CHECK(run.script.calls == 8);
  CHECK(run.script.consumed == "abcdefgh");
  CHECK(run.script.chunkSizes == (std::vector<size_t>{2, 3, 3}));
}

void testAbortAfterConsecutiveTimeouts() {
  const ReadPolicy policy{.maxConsecutiveTimeouts = 2, .deadlineMs = 60000};
  StreamRun run = runStream(
      8, 8,
      {Step::chunk("ab", 10), Step::timeout(20), Step::timeout(30),
       Step::chunk("cdefgh", 40)},
      policy);
  CHECK(run.result.error == ReadError::Timeout);
  CHECK(run.result.bytesRead == 2);
  CHECK(run.result.timeouts == 2);
  // The timeout limit aborts before the trailing chunk is ever requested.
  CHECK(run.script.calls == 3);
  CHECK(run.script.next == 3);
  CHECK(run.script.consumed == "ab");
}

void testNoProgressDeadline() {
  // Progress at 90 ms restarts the no-progress clock; 60 ms later (150) the
  // deadline has not elapsed, but at 190 it has been 100 ms since the last byte.
  const ReadPolicy policy{.maxConsecutiveTimeouts = 100, .deadlineMs = 100};
  StreamRun resetByProgress = runStream(
      4, 4,
      {Step::chunk("ab", 90), Step::timeout(150), Step::timeout(190),
       Step::chunk("cd", 200)},
      policy);
  CHECK(resetByProgress.result.error == ReadError::Deadline);
  CHECK(resetByProgress.result.bytesRead == 2);
  CHECK(resetByProgress.result.timeouts == 2);
  CHECK(resetByProgress.script.calls == 3);
  CHECK(resetByProgress.script.consumed == "ab");

  // Exactly at the deadline the deadline verdict wins over the timeout verdict,
  // even when the consecutive-timeout limit is much larger.
  StreamRun exact = runStream(
      4, 4, {Step::timeout(100)}, policy);
  CHECK(exact.result.error == ReadError::Deadline);
  CHECK(exact.result.bytesRead == 0);
  CHECK(exact.result.timeouts == 1);
  CHECK(exact.script.calls == 1);

  // A chunk arriving before the deadline resets the budget and lets the upload
  // finish even though the total elapsed time exceeds the deadline window.
  StreamRun longButLive = runStream(
      4, 4,
      {Step::chunk("ab", 80), Step::chunk("cd", 160)},
      policy);
  CHECK(longButLive.result.error == ReadError::None);
  CHECK(longButLive.result.bytesRead == 4);
  CHECK(longButLive.result.timeouts == 0);
  CHECK(longButLive.script.calls == 2);
  CHECK(longButLive.script.consumed == "abcd");

  // The deadline is also enforced before a receive call when the clock has
  // already moved past it.
  int nowCalls = 0;
  int calls = 0;
  char buffer[4];
  const ReadResult expiredBeforeRecv = streamFixedLength(
      4, 4, buffer,
      [&](char *, size_t) {
        ++calls;
        return RecvOutcome{1, false};
      },
      [](char *, size_t) { return true; },
      [&] { return ++nowCalls == 1 ? 0 : 100; }, policy);
  CHECK(expiredBeforeRecv.error == ReadError::Deadline);
  CHECK(calls == 0);
}

void testWriteFailureStopsStream() {
  const ReadPolicy policy{.maxConsecutiveTimeouts = 3, .deadlineMs = 15000};
  StreamRun run = runStream(
      8, 8,
      {Step::chunk("ab", 10), Step::chunk("cdef", 20), Step::chunk("gh", 30)},
      policy, /*failWriteAt=*/2);
  CHECK(run.result.error == ReadError::RecvFailed);
  CHECK(run.result.bytesRead == 2);
  CHECK(run.result.timeouts == 0);
  CHECK(run.script.calls == 2);
  CHECK(run.script.consumed == "ab");
  CHECK(run.script.chunkSizes == (std::vector<size_t>{2}));
}

void testCloseErrorOversizeAndEmpty() {
  const ReadPolicy policy{.maxConsecutiveTimeouts = 3, .deadlineMs = 15000};

  StreamRun closed = runStream(
      6, 6, {Step::chunk("ab", 10), Step::close(20)}, policy);
  CHECK(closed.result.error == ReadError::EarlyClose);
  CHECK(closed.result.bytesRead == 2);
  CHECK(closed.script.consumed == "ab");

  StreamRun errored = runStream(
      6, 6, {Step::error(10)}, policy);
  CHECK(errored.result.error == ReadError::RecvFailed);
  CHECK(errored.result.bytesRead == 0);
  CHECK(errored.script.consumed.empty());

  StreamRun oversize = runStream(
      6, 6, {Step::oversize(10)}, policy);
  CHECK(oversize.result.error == ReadError::RecvFailed);
  CHECK(oversize.result.bytesRead == 0);
  CHECK(oversize.script.consumed.empty());

  StreamRun empty = runStream(0, 6, {}, policy);
  CHECK(empty.result.error == ReadError::None);
  CHECK(empty.result.bytesRead == 0);
  CHECK(empty.script.calls == 0);

  uint64_t clock = 0;
  int calls = 0;
  char buffer[4];
  const ReadResult zeroChunk = streamFixedLength(
      4, 0, buffer,
      [&](char *, size_t) {
        ++calls;
        return RecvOutcome{1, false};
      },
      [](char *, size_t) { return true; },
      [&] { return clock; }, policy);
  CHECK(zeroChunk.error == ReadError::RecvFailed);
  CHECK(calls == 0);
}

void testErrorTextsAreStillShared() {
  CHECK(ReadError::Timeout != ReadError::Deadline);
  CHECK(std::strlen(errorText(ReadError::Timeout)) > 0);
  CHECK(std::strlen(errorText(ReadError::Deadline)) > 0);
}

}  // namespace

int main() {
  testNormalUploadNoTimeouts();
  testPartialReadsAndTimeoutRetrySequence();
  testAbortAfterConsecutiveTimeouts();
  testNoProgressDeadline();
  testWriteFailureStopsStream();
  testCloseErrorOversizeAndEmpty();
  testErrorTextsAreStillShared();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
