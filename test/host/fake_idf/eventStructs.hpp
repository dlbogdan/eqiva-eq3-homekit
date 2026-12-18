#pragma once

#include <cstdint>
#include <vector>

enum HomekitEventType : uint8_t {
  ACCESSDATA_CHANGED = 2,
};

struct HomekitEvent {
  HomekitEventType type;
  std::vector<uint8_t> data;
};

namespace alpaca {
template <typename T>
inline void serialize(const T&, std::vector<uint8_t>&) {}
}  // namespace alpaca
