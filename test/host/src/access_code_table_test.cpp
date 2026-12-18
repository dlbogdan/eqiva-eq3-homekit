// Host tests for the pure access-code table (M5/M9):
// validation (including update ignore-self duplicates), ID allocation,
// max-code enforcement, persistence failure rollback and purge ordering.

#include "AccessCodeTable.hpp"

#include <cstdio>
#include <functional>
#include <vector>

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

struct Harness {
  std::vector<AccessCode> persisted;
  bool persist_ok = true;
  bool erase_ok = true;
  int persist_calls = 0;
  int erase_calls = 0;
  AccessCodeTable table;

  Harness(uint8_t min_len = 4, uint8_t max_len = 8, uint8_t max_codes = 2)
      : table(min_len, max_len, max_codes,
              [this](const std::vector<AccessCode> &codes) {
                ++persist_calls;
                if (!persist_ok) return false;
                persisted = codes;
                return true;
              },
              [this]() {
                ++erase_calls;
                return erase_ok;
              }) {}
};

void testAddListReadAndLimits() {
  Harness h;
  AccessCode result{};

  CHECK(h.table.add("1234", result) == AccessCodeStatus::Success);
  CHECK(result.id == 1);
  CHECK(result.code == "1234");
  CHECK(result.status == AccessCodeStatus::Success);
  CHECK(h.persisted.size() == 1);
  CHECK(h.persisted.size() == 1 && h.persisted[0].code == "1234");

  CHECK(h.table.add("5678", result) == AccessCodeStatus::Success);
  CHECK(result.id == 2);
  CHECK(h.table.size() == 2);
  CHECK(h.table.validateCode("1234"));
  CHECK(h.table.validateCode("5678"));
  CHECK(!h.table.validateCode("9999"));

  AccessCode read{};
  CHECK(h.table.read(1, read));
  CHECK(read.code == "1234");
  CHECK(!h.table.read(99, read));

  auto codes = h.table.list();
  CHECK(codes.size() == 2);
  CHECK(codes.size() == 2 && codes[0].id == 1 && codes[1].id == 2);

  // Third valid code is refused by max_codes without touching persistence.
  const int calls_before = h.persist_calls;
  CHECK(h.table.add("9012", result) == AccessCodeStatus::ExceededMax);
  CHECK(result.status == AccessCodeStatus::ExceededMax);
  CHECK(result.code == "9012");
  CHECK(h.table.size() == 2);
  CHECK(h.persist_calls == calls_before);
}

void testValidation() {
  Harness h;
  AccessCode result{};
  CHECK(h.table.add("1234", result) == AccessCodeStatus::Success);
  CHECK(h.table.add("5678", result) == AccessCodeStatus::Success);
  const int calls_before = h.persist_calls;

  CHECK(h.table.add("123", result) == AccessCodeStatus::TooShort);
  CHECK(result.status == AccessCodeStatus::TooShort);
  CHECK(h.table.add("123456789", result) == AccessCodeStatus::TooLong);
  CHECK(result.status == AccessCodeStatus::TooLong);
  CHECK(h.table.add("12a4", result) == AccessCodeStatus::InvalidChar);
  CHECK(result.status == AccessCodeStatus::InvalidChar);
  CHECK(h.table.add("1234", result) == AccessCodeStatus::Duplicate);
  CHECK(result.status == AccessCodeStatus::Duplicate);
  CHECK(h.persist_calls == calls_before);

  CHECK(h.table.validate_constraints("1234") == AccessCodeStatus::Duplicate);
  CHECK(h.table.validate_constraints("1234", 1) == AccessCodeStatus::Success);
  CHECK(h.table.validate_constraints("12x4", 1) == AccessCodeStatus::InvalidChar);
}

void testUpdateValidationAndPersistenceFailure() {
  Harness h;
  AccessCode result{};
  CHECK(h.table.add("1234", result) == AccessCodeStatus::Success);
  CHECK(h.table.add("5678", result) == AccessCodeStatus::Success);
  const std::vector<AccessCode> before = h.persisted;
  const int calls_before = h.persist_calls;

  // Validation failures never reach persistence and leave the table unchanged.
  CHECK(h.table.update(2, "1234", result) == AccessCodeStatus::Duplicate);
  CHECK(result.id == 2 && result.status == AccessCodeStatus::Duplicate);
  CHECK(h.table.update(2, "123", result) == AccessCodeStatus::TooShort);
  CHECK(h.table.update(2, "123456789", result) == AccessCodeStatus::TooLong);
  CHECK(h.table.update(2, "12a4", result) == AccessCodeStatus::InvalidChar);
  CHECK(h.table.update(99, "2468", result) == AccessCodeStatus::DoesNotExist);
  CHECK(result.id == 99 && result.status == AccessCodeStatus::DoesNotExist);
  CHECK(h.persist_calls == calls_before);
  AccessCode read{};
  CHECK(h.table.read(2, read) && read.code == "5678");

  // Updating an entry to the same code it already has is allowed (self-match ignored).
  CHECK(h.table.update(2, "5678", result) == AccessCodeStatus::Success);
  CHECK(result.id == 2 && result.code == "5678");
  CHECK(h.persist_calls == calls_before + 1);
  CHECK(h.table.validateCode("5678"));

  // A persistence failure returns Unknown and leaves both RAM and the last blob unchanged.
  h.persist_ok = false;
  CHECK(h.table.update(2, "9999", result) == AccessCodeStatus::Unknown);
  CHECK(result.status == AccessCodeStatus::Unknown);
  CHECK(h.table.validateCode("5678"));
  CHECK(!h.table.validateCode("9999"));
  CHECK(h.persisted.size() == before.size() && h.persisted[1].code == "5678");
  h.persist_ok = true;

  CHECK(h.table.update(2, "9999", result) == AccessCodeStatus::Success);
  CHECK(h.table.validateCode("9999"));
  CHECK(!h.table.validateCode("5678"));
  CHECK(h.persisted.size() == 2 && h.persisted[1].code == "9999");
}

void testAddPersistenceFailureKeepsId() {
  Harness h;
  AccessCode result{};
  h.persist_ok = false;
  CHECK(h.table.add("1234", result) == AccessCodeStatus::Unknown);
  CHECK(result.status == AccessCodeStatus::Unknown);
  CHECK(h.table.size() == 0);
  CHECK(h.persisted.empty());
  h.persist_ok = true;
  CHECK(h.table.add("1234", result) == AccessCodeStatus::Success);
  CHECK(result.id == 1);
}

void testRemove() {
  Harness h;
  AccessCode result{};
  CHECK(h.table.add("1234", result) == AccessCodeStatus::Success);
  CHECK(h.table.add("5678", result) == AccessCodeStatus::Success);
  const std::vector<AccessCode> before = h.persisted;

  CHECK(h.table.remove(99, result) == AccessCodeStatus::DoesNotExist);
  CHECK(result.id == 99 && result.status == AccessCodeStatus::DoesNotExist);

  h.persist_ok = false;
  CHECK(h.table.remove(2, result) == AccessCodeStatus::Unknown);
  CHECK(result.id == 2 && result.status == AccessCodeStatus::Unknown);
  CHECK(h.table.size() == 2);
  CHECK(h.table.validateCode("5678"));
  CHECK(h.persisted.size() == before.size());
  h.persist_ok = true;

  CHECK(h.table.remove(2, result) == AccessCodeStatus::Success);
  CHECK(result.id == 2 && result.status == AccessCodeStatus::Success);
  CHECK(h.table.size() == 1);
  CHECK(h.table.validateCode("1234"));
  CHECK(!h.table.validateCode("5678"));
  CHECK(h.persisted.size() == 1 && h.persisted[0].code == "1234");

  CHECK(h.table.remove(1, result) == AccessCodeStatus::Success);
  CHECK(h.table.size() == 0);
  CHECK(h.persisted.empty());

  // IDs are not reused after remove; purge resets allocation.
  CHECK(h.table.add("2468", result) == AccessCodeStatus::Success);
  CHECK(result.id == 3);
}

void testPurge() {
  Harness h;
  AccessCode result{};
  CHECK(h.table.add("1234", result) == AccessCodeStatus::Success);
  CHECK(h.table.add("5678", result) == AccessCodeStatus::Success);

  // Erase failure leaves both RAM and persisted state untouched.
  h.erase_ok = false;
  CHECK(!h.table.purge());
  CHECK(h.erase_calls == 1);
  CHECK(h.table.size() == 2);
  CHECK(h.table.validateCode("1234"));

  h.erase_ok = true;
  CHECK(h.table.purge());
  CHECK(h.erase_calls == 2);
  CHECK(h.table.size() == 0);
  CHECK(!h.table.validateCode("1234"));
  CHECK(!h.table.validateCode("5678"));

  // Next allocation starts from 1 again after a successful purge.
  CHECK(h.table.add("2468", result) == AccessCodeStatus::Success);
  CHECK(result.id == 1);
}

void testLoadContinuesIds() {
  Harness h(4, 8, 3);
  h.table.load({AccessCode{5, "1111", 0, 0}, AccessCode{9, "2222", 0, 0}});
  CHECK(h.table.size() == 2);
  CHECK(h.table.validateCode("1111"));
  CHECK(h.table.validateCode("2222"));
  AccessCode result{};
  CHECK(h.table.add("3333", result) == AccessCodeStatus::Success);
  CHECK(result.id == 10);
  CHECK(h.table.validate_constraints("3333") == AccessCodeStatus::Duplicate);
}

}  // namespace

int main() {
  testAddListReadAndLimits();
  testValidation();
  testUpdateValidationAndPersistenceFailure();
  testAddPersistenceFailureKeepsId();
  testRemove();
  testPurge();
  testLoadContinuesIds();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
