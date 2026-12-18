#pragma once

#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>

// Copy-on-read config state and atomic apply/persist/commit/publish helpers
// (L17). Free of ESP-IDF types so the ordering and concurrency rules can be
// exercised on the host, including under ThreadSanitizer.
namespace configtx {

template <typename T>
T snapshot(std::mutex& mutex, const T& live) {
  std::lock_guard<std::mutex> lock(mutex);
  return live;
}

// Runs one read-modify-write cycle under `mutex`:
//   1. snapshot the current state and build a candidate copy;
//   2. apply/validate the candidate (rejecting leaves live state untouched);
//   3. persist the candidate (failure leaves live state untouched);
//   4. commit the candidate to live state while still holding the lock;
//   5. release the lock and invoke publish(old, new) only after commit.
//
// Readers therefore observe either the old state or the fully committed new
// state, and change events are only published after persistence succeeded.
template <typename SnapshotFn, typename CommitFn, typename ApplyFn,
          typename PersistFn, typename PublishFn>
bool updateAndPublish(std::mutex& mutex,
                      SnapshotFn&& snapshotFn,
                      CommitFn&& commitFn,
                      ApplyFn&& applyFn,
                      PersistFn&& persistFn,
                      PublishFn&& publishFn) {
  using State = std::decay_t<std::invoke_result_t<SnapshotFn&>>;
  std::optional<State> oldState;
  std::optional<State> newState;
  {
    std::lock_guard<std::mutex> lock(mutex);
    oldState.emplace(snapshotFn());
    newState.emplace(*oldState);
    if (!applyFn(*newState)) return false;
    if (!persistFn(*newState)) return false;
    commitFn(*newState);
  }
  publishFn(static_cast<const State&>(*oldState),
            static_cast<const State&>(*newState));
  return true;
}

}  // namespace configtx
