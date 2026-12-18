#pragma once

#include <cstddef>
#include <cstdint>

// Minimal stand-ins for the app event wires touched by ReaderDataManager.
inline constexpr int HK_EVENT = 0;
inline constexpr int HK_INTERNAL_EVENT = 0;

namespace FakeEventLoop {
inline int publish_count = 0;
}

namespace AppEventLoop {

inline void publish(int, int, const void*, size_t) {
  ++FakeEventLoop::publish_count;
}

}  // namespace AppEventLoop
