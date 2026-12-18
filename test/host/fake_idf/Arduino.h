#pragma once

// Minimal Arduino surface needed to compile HomeSpan's TLV8.cpp on the host
// for the access-code manager TLV response tests.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

struct FakeSerial {
  template <typename... Args>
  void printf(const char*, Args&&...) {}
};

inline FakeSerial Serial;

class String {
public:
  String() = default;
  String(const char* text) : value_(text != nullptr ? text : "") {}
  String(int value) : value_(std::to_string(value)) {}
  String(unsigned value) : value_(std::to_string(value)) {}
  String(uint8_t value) : value_(std::to_string(static_cast<unsigned>(value))) {}

  String operator+(const String& other) const {
    String combined;
    combined.value_ = value_ + other.value_;
    return combined;
  }
  const char* c_str() const { return value_.c_str(); }
  bool empty() const { return value_.empty(); }

private:
  std::string value_;
};
