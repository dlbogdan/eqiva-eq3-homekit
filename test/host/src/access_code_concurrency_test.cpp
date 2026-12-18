// Host concurrency test for AccessCodeTable (M9): readers run validateCode()
// and list() snapshots while writers add/update/remove/purge under -fsanitize=thread.

#include "AccessCodeTable.hpp"

#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<int> g_errors{0};

void fail(const char* what) {
  ++g_errors;
  std::fprintf(stderr, "FAIL %s\n", what);
}

AccessCodeTable make_table() {
  return AccessCodeTable(4, 4, 64,
                         [](const std::vector<AccessCode>&) { return true; },
                         []() { return true; });
}

bool valid_entry(const AccessCode& entry) {
  if (entry.id == 0 || entry.code.size() != 4) return false;
  for (char c : entry.code) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

void check_snapshot(const std::vector<AccessCode>& codes) {
  for (size_t i = 0; i < codes.size(); ++i) {
    if (!valid_entry(codes[i])) {
      fail("snapshot contains a torn entry");
      return;
    }
    for (size_t j = i + 1; j < codes.size(); ++j) {
      if (codes[i].id == codes[j].id || codes[i].code == codes[j].code) {
        fail("snapshot contains duplicate id/code");
        return;
      }
    }
  }
}

}  // namespace

int main() {
  AccessCodeTable table = make_table();
  std::atomic<bool> done{false};

  auto writer = [&](int base) {
    for (int i = 0; i < 600; ++i) {
      char code[8];
      std::snprintf(code, sizeof(code), "%04u", static_cast<unsigned>((base + i) % 10000));
      AccessCode result{};
      const uint8_t added = table.add(code, result);
      if (added == AccessCodeStatus::Success) {
        if ((i % 3) == 0) {
          char next[8];
          std::snprintf(next, sizeof(next), "%04u", static_cast<unsigned>((base + i + 5000) % 10000));
          AccessCode updated{};
          const uint8_t status = table.update(result.id, next, updated);
          if (status != AccessCodeStatus::Success && status != AccessCodeStatus::Duplicate &&
              status != AccessCodeStatus::DoesNotExist && status != AccessCodeStatus::Unknown) {
            fail("unexpected update status");
          }
        } else if ((i % 5) == 0) {
          AccessCode removed{};
          const uint8_t status = table.remove(result.id, removed);
          if (status != AccessCodeStatus::Success && status != AccessCodeStatus::DoesNotExist) {
            fail("unexpected remove status");
          }
        }
      } else if (added != AccessCodeStatus::Duplicate && added != AccessCodeStatus::ExceededMax &&
                 added != AccessCodeStatus::Unknown) {
        fail("unexpected add status");
      }
      if ((i % 37) == 0) {
        table.purge();
      }
    }
  };

  auto reader = [&]() {
    while (!done.load(std::memory_order_relaxed)) {
      check_snapshot(table.list());
      (void)table.validateCode("0001");
      (void)table.validateCode("9999");
      AccessCode out{};
      (void)table.read(1, out);
    }
  };

  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) readers.emplace_back(reader);
  std::thread w1(writer, 1000);
  std::thread w2(writer, 6000);
  w1.join();
  w2.join();
  done.store(true);
  for (auto& thread : readers) thread.join();

  if (g_errors.load() != 0) {
    std::fprintf(stderr, "%d error(s)\n", g_errors.load());
    return 1;
  }
  std::printf("access_code_concurrency: ok\n");
  return 0;
}
