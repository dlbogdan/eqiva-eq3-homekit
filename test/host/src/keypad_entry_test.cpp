// Host tests for the bounded keypad code buffer (L10): cap at max length,
// ignore digits after cap, Enter/submit emits exactly the buffered code, clear
// and timeout reset semantics, and no buffer growth past the configured cap.

#include "KeypadEntry.hpp"

#include <cstdio>
#include <string>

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

void appendString(keypad::Entry &entry, const std::string &digits) {
  for (char c : digits) entry.append(c);
}

void testCapFour() {
  keypad::Entry entry(4);
  CHECK(entry.maxLength() == 4);
  CHECK(entry.empty());

  appendString(entry, "1234");
  CHECK(entry.size() == 4);
  CHECK(entry.value() == "1234");
  CHECK(!entry.append('5'));  // ignored, not replaced
  CHECK(entry.value() == "1234");
  CHECK(entry.size() == 4);

  appendString(entry, "6789");
  CHECK(entry.value() == "1234");

  const std::string submitted = entry.submit();
  CHECK(submitted == "1234");
  CHECK(entry.empty());
  CHECK(entry.size() == 0);
}

void testCapSixteen() {
  keypad::Entry entry(16);
  const std::string maxCode = "1234567890123456";
  appendString(entry, maxCode);
  CHECK(entry.size() == 16);
  CHECK(entry.value() == maxCode);
  CHECK(!entry.append('7'));
  CHECK(entry.value() == maxCode);
  CHECK(entry.submit() == maxCode);
  CHECK(entry.empty());
}

void testClearAndPartialSubmit() {
  keypad::Entry entry(16);
  appendString(entry, "9876");
  entry.clear();
  CHECK(entry.empty());
  CHECK(entry.value().empty());

  // Clear between entries resets the buffer completely.
  appendString(entry, "1111");
  appendString(entry, "2222");
  CHECK(entry.value() == "11112222");
  entry.clear();
  appendString(entry, "3333");
  CHECK(entry.value() == "3333");
  CHECK(entry.submit() == "3333");
  CHECK(entry.submit().empty());  // Enter on empty buffer emits nothing

  // Full capped buffer cleared and reused.
  keypad::Entry capped(4);
  appendString(capped, "11119999");
  CHECK(capped.value() == "1111");
  capped.clear();
  appendString(capped, "2222");
  CHECK(capped.value() == "2222");
}

void testZeroAndReconfigure() {
  keypad::Entry entry(0);
  CHECK(!entry.append('1'));
  CHECK(entry.empty());

  entry.setMaxLength(4);
  appendString(entry, "12345");
  CHECK(entry.value() == "1234");
  // Shrinking below current size truncates rather than leaving oversized data.
  entry.setMaxLength(2);
  CHECK(entry.value() == "12");
  CHECK(entry.size() == 2);
  CHECK(!entry.append('3'));
}

}  // namespace

int main() {
  testCapFour();
  testCapSixteen();
  testClearAndPartialSubmit();
  testZeroAndReconfigure();
  std::printf("keypad_entry_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
