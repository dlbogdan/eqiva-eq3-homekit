#pragma once

#include <string>

namespace fmt {

template <typename... Args>
inline std::string format(const char* format_str, Args...) {
  return std::string(format_str);
}

}  // namespace fmt
