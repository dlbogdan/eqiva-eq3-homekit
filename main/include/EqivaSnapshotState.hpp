#pragma once

#include <mutex>
#include <utility>

// Thread-safe holder for EqivaController's diagnostics snapshot (L18).
//
// Writers update related fields in one critical section; readers get an
// isolated copy or read a field under the same lock. This keeps the worker's
// poll gate, refreshSnapshotRecord(), applyResult() and /eqiva/status from
// racing over m_last or observing a half-applied snapshot. Free of ESP-IDF
// types so the locking can be exercised on the host, including under
// ThreadSanitizer.
namespace eqivaRuntime {

template <typename Snapshot>
class SnapshotState {
public:
  template <typename Fn>
  void update(Fn &&fn) {
    std::lock_guard<std::mutex> lock(m_mutex);
    fn(m_value);
  }

  template <typename Fn>
  auto read(Fn &&fn) const -> decltype(fn(std::declval<const Snapshot &>())) {
    std::lock_guard<std::mutex> lock(m_mutex);
    return fn(m_value);
  }

  Snapshot copy() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_value;
  }

private:
  mutable std::mutex m_mutex;
  Snapshot m_value{};
};

}  // namespace eqivaRuntime
