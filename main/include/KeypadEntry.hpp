#pragma once

// Bounded keypad code buffer (L10). Extracted from KeypadManager so the cap,
// submit and clear semantics can be checked without ESP-IDF/FreeRTOS.
//
// Policy: a digit after the configured maximum length is ignored (not replaced
// and not appended); the buffer never grows past maxLength(). Submit returns an
// owned copy of the entered code and clears the buffer, matching the Enter key.

#include <cstddef>
#include <string>
#include <utility>

namespace keypad {

class Entry {
public:
  explicit Entry(size_t max_length = 16) {
    setMaxLength(max_length);
  }

  void setMaxLength(size_t max_length) {
    max_length_ = max_length;
    if (value_.size() > max_length_) {
      value_.resize(max_length_);
    }
    value_.reserve(max_length_);
  }

  size_t maxLength() const {
    return max_length_;
  }

  /** Append one key if there is room; returns false when the buffer is full. */
  bool append(char key) {
    if (value_.size() >= max_length_) {
      return false;
    }
    value_.push_back(key);
    return true;
  }

  void clear() {
    value_.clear();
  }

  bool empty() const {
    return value_.empty();
  }

  size_t size() const {
    return value_.size();
  }

  const std::string &value() const {
    return value_;
  }

  /** Enter: return the buffered code and clear it. */
  std::string submit() {
    std::string code = std::move(value_);
    value_.clear();
    return code;
  }

private:
  size_t max_length_ = 16;
  std::string value_;
};

}  // namespace keypad
