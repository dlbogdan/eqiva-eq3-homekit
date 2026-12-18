#pragma once

// Bounded fixed-length body reader for HTTP handlers, free of ESP-IDF types.
//
// The caller supplies a receive callback (bytes / peer close / error / timeout)
// and a monotonic millisecond clock. The budget aborts after a bounded number of
// consecutive socket timeouts *or* a wall-clock no-progress deadline; both reset
// whenever a chunk arrives, so a slow but live peer is allowed to finish while a
// stalled one cannot hold a handler forever. The policy is reusable by the OTA
// receive loop (L1).
//
// Host tests: test/host/src/http_body_reader_test.cpp,
// test/host/src/ota_deadline_test.cpp.

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace httpbody {

enum class ReadError : uint8_t {
  None,
  TooLarge,
  /** More consecutive socket timeouts than the policy allows. */
  Timeout,
  /** No body byte arrived within the policy's no-progress deadline. */
  Deadline,
  /** The peer closed the connection before content_len bytes arrived. */
  EarlyClose,
  /** A non-timeout receive error, invalid callback result or null output. */
  RecvFailed,
};

struct ReadPolicy {
  /** Abort after this many consecutive socket timeouts without progress. */
  uint32_t maxConsecutiveTimeouts = 3;
  /** Abort after this many milliseconds without receiving a byte; 0 disables. */
  uint64_t deadlineMs = 15000;
};

struct RecvOutcome {
  /** >0 bytes received, 0 peer closed, <0 non-timeout socket error. */
  int status = 0;
  bool timedOut = false;
};

struct ReadResult {
  ReadError error = ReadError::None;
  size_t bytesRead = 0;
  uint32_t timeouts = 0;
};

inline const char *errorText(ReadError error) {
  switch (error) {
    case ReadError::None:
      return "";
    case ReadError::TooLarge:
      return "Request body too large";
    case ReadError::Timeout:
    case ReadError::Deadline:
      return "Request body timed out";
    case ReadError::EarlyClose:
      return "Request body ended early";
    case ReadError::RecvFailed:
      return "Failed to read request body";
  }
  return "";
}

/**
 * @brief Tracks consecutive timeouts and time since the last received byte.
 */
class ReceiveBudget {
public:
  ReceiveBudget(uint64_t nowMs, ReadPolicy policy)
      : policy_(policy), lastProgressMs_(nowMs) {}

  void onProgress(uint64_t nowMs) {
    lastProgressMs_ = nowMs;
    consecutiveTimeouts_ = 0;
  }

  enum class Verdict : uint8_t { Continue, Timeout, Deadline };

  /** Record one socket timeout and report whether the caller must abort now. */
  Verdict onTimeout(uint64_t nowMs) {
    if (consecutiveTimeouts_ != UINT32_MAX) {
      ++consecutiveTimeouts_;
    }
    if (deadlineExceeded(nowMs)) {
      return Verdict::Deadline;
    }
    if (consecutiveTimeouts_ >= policy_.maxConsecutiveTimeouts) {
      return Verdict::Timeout;
    }
    return Verdict::Continue;
  }

  bool deadlineExceeded(uint64_t nowMs) const {
    if (policy_.deadlineMs == 0) {
      return false;
    }
    return elapsedMs(nowMs) >= policy_.deadlineMs;
  }

  uint64_t elapsedMs(uint64_t nowMs) const {
    return nowMs >= lastProgressMs_ ? nowMs - lastProgressMs_ : 0;
  }

  uint32_t consecutiveTimeouts() const { return consecutiveTimeouts_; }

private:
  ReadPolicy policy_;
  uint64_t lastProgressMs_;
  uint32_t consecutiveTimeouts_ = 0;
};

/**
 * @brief Read exactly `contentLength` bytes into `out`, NUL-terminating it.
 *
 * `out` must have room for `maxLength + 1` bytes. A `contentLength` above
 * `maxLength` fails with TooLarge without calling `recv`. On success
 * `out[contentLength] = '\0'` and `bytesRead == contentLength`; on failure
 * `bytesRead` is the partial count and the output may be partial.
 */
template <typename RecvFn, typename NowMsFn>
ReadResult readFixedLength(size_t contentLength, size_t maxLength, char *out,
                           RecvFn &&recv, NowMsFn &&nowMs,
                           ReadPolicy policy = {}) {
  ReadResult result;
  if (contentLength > maxLength) {
    result.error = ReadError::TooLarge;
    return result;
  }
  if (contentLength == 0) {
    if (out != nullptr) {
      out[0] = '\0';
    }
    return result;
  }
  if (out == nullptr) {
    result.error = ReadError::RecvFailed;
    return result;
  }

  ReceiveBudget budget(nowMs(), policy);
  size_t received = 0;
  while (received < contentLength) {
    uint64_t now = nowMs();
    if (budget.deadlineExceeded(now)) {
      result.error = ReadError::Deadline;
      result.bytesRead = received;
      return result;
    }

    const size_t want = contentLength - received;
    const RecvOutcome chunk = recv(out + received, want);
    now = nowMs();

    if (chunk.timedOut) {
      ++result.timeouts;
      const ReceiveBudget::Verdict verdict = budget.onTimeout(now);
      if (verdict == ReceiveBudget::Verdict::Deadline) {
        result.error = ReadError::Deadline;
        result.bytesRead = received;
        return result;
      }
      if (verdict == ReceiveBudget::Verdict::Timeout) {
        result.error = ReadError::Timeout;
        result.bytesRead = received;
        return result;
      }
      continue;
    }

    if (chunk.status > 0) {
      if (static_cast<size_t>(chunk.status) > want) {
        result.error = ReadError::RecvFailed;
        result.bytesRead = received;
        return result;
      }
      received += static_cast<size_t>(chunk.status);
      budget.onProgress(now);
      continue;
    }

    result.error = chunk.status == 0 ? ReadError::EarlyClose : ReadError::RecvFailed;
    result.bytesRead = received;
    return result;
  }

  out[contentLength] = '\0';
  result.bytesRead = contentLength;
  return result;
}

/**
 * @brief Stream exactly `contentLength` bytes to a chunk callback.
 *
 * Unlike readFixedLength(), this is for binary streams (the OTA task) where each
 * received chunk is consumed immediately rather than kept in one output buffer.
 * `recv(buffer, want)` places bytes in `buffer`; `onChunk(buffer, count)` consumes
 * them and returns false to abort (e.g. a flash write failure). The same timeout
 * retry and no-progress deadline budget applies, and every received byte resets
 * both. On failure `bytesRead` counts only chunks already accepted by onChunk.
 */
template <typename RecvFn, typename ChunkFn, typename NowMsFn>
ReadResult streamFixedLength(size_t contentLength, size_t chunkSize, char *buffer,
                             RecvFn &&recv, ChunkFn &&onChunk, NowMsFn &&nowMs,
                             ReadPolicy policy = {}) {
  ReadResult result;
  if (contentLength == 0) {
    return result;
  }
  if (buffer == nullptr || chunkSize == 0) {
    result.error = ReadError::RecvFailed;
    return result;
  }

  ReceiveBudget budget(nowMs(), policy);
  size_t received = 0;
  while (received < contentLength) {
    uint64_t now = nowMs();
    if (budget.deadlineExceeded(now)) {
      result.error = ReadError::Deadline;
      result.bytesRead = received;
      return result;
    }

    const size_t want = std::min(chunkSize, contentLength - received);
    const RecvOutcome chunk = recv(buffer, want);
    now = nowMs();

    if (chunk.timedOut) {
      ++result.timeouts;
      const ReceiveBudget::Verdict verdict = budget.onTimeout(now);
      if (verdict == ReceiveBudget::Verdict::Deadline) {
        result.error = ReadError::Deadline;
        result.bytesRead = received;
        return result;
      }
      if (verdict == ReceiveBudget::Verdict::Timeout) {
        result.error = ReadError::Timeout;
        result.bytesRead = received;
        return result;
      }
      continue;
    }

    if (chunk.status > 0) {
      if (static_cast<size_t>(chunk.status) > want ||
          !onChunk(buffer, static_cast<size_t>(chunk.status))) {
        result.error = ReadError::RecvFailed;
        result.bytesRead = received;
        return result;
      }
      received += static_cast<size_t>(chunk.status);
      budget.onProgress(now);
      continue;
    }

    result.error = chunk.status == 0 ? ReadError::EarlyClose : ReadError::RecvFailed;
    result.bytesRead = received;
    return result;
  }

  result.bytesRead = received;
  return result;
}

}  // namespace httpbody
