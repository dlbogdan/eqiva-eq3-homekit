#pragma once

#include <cstdint>
#include <mutex>

// Volatile admission and completion state for the single BLE worker. No BLE or
// event-bus operation runs under this mutex; send must be a nonblocking enqueue.
class EqivaRequests {
public:
  static constexpr uint32_t expiryMs = 120000;
  struct State {
    uint32_t seq = 0;
    int target = -1;
    uint32_t since = 0;
    bool awaitingRead = false;
    uint32_t lastFinished = 0;
    const char *verdict = "none";

    bool live(uint32_t id) const { return target >= 0 && seq == id; }
    bool expired(uint32_t now) const { return target >= 0 && now - since >= expiryMs; }
    bool ownsResult(uint32_t id, bool reconcile, bool status) const {
      return live(id) && (reconcile || (status && awaitingRead));
    }
  };

  struct Receipt {
    uint32_t seq = 0;
    uint32_t replaced = 0;
    const char *replacedVerdict = nullptr;
  };

  template<class Clock, class Send>
  Receipt admit(int target, Clock clock, Send send) {
    std::lock_guard lock(mutex);
    const uint32_t now = clock();
    uint32_t next = state.seq + 1;
    if (next == 0) next = 1;
    if (!send(next)) return {};
    Receipt accepted{.seq = next};
    if (state.target >= 0) {
      state.lastFinished = state.seq;
      state.verdict = state.expired(now) ? "expired" : "superseded";
      accepted.replaced = state.seq;
      accepted.replacedVerdict = state.verdict;
    }
    state.seq = next;
    state.target = target;
    state.since = now;
    state.awaitingRead = false;
    return accepted;
  }

  State snapshot() const {
    std::lock_guard lock(mutex);
    return state;
  }

  void awaitRead(uint32_t seq) {
    std::lock_guard lock(mutex);
    if (state.live(seq)) state.awaitingRead = true;
  }

  bool finish(uint32_t seq, const char *verdict) {
    std::lock_guard lock(mutex);
    if (!state.live(seq)) return false;
    state.lastFinished = seq;
    state.verdict = verdict;
    state.target = -1;
    state.awaitingRead = false;
    return true;
  }

private:
  mutable std::mutex mutex;
  State state;
};
