// Host concurrency test for EqivaController's diagnostics snapshot holder (L18):
// related snapshot fields are written in one critical section, readers get an
// isolated coherent copy, and the worker's registered flag is read under the
// same lock. Built a second time with -fsanitize=thread when EQIVA_HOST_TSAN=ON.

#include "EqivaSnapshotState.hpp"

#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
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

struct TestSnapshot {
  uint32_t revision = 0;
  bool registered = false;
  std::string address;
  int userId = 255;
  bool credentialConfirmed = false;
  bool pendingPairing = false;
  uint16_t pollIntervalSec = 0;
  bool persistentLink = false;
  int cccdMode = 1;
};

void writeRevision(TestSnapshot &snap, uint32_t revision) {
  snap.revision = revision;
  snap.registered = (revision % 3) != 0;
  snap.address = snap.registered
      ? std::string(17, static_cast<char>('0' + (revision % 10)))
      : std::string{};
  snap.userId = snap.registered ? static_cast<int>(revision % 4) : 255;
  snap.credentialConfirmed = snap.registered && ((revision % 5) != 0);
  snap.pendingPairing = snap.registered && !snap.credentialConfirmed;
  snap.pollIntervalSec = static_cast<uint16_t>(revision % 1000);
  snap.persistentLink = (revision % 2) == 0;
  snap.cccdMode = static_cast<int>(revision % 2);
}

bool consistent(const TestSnapshot &snap) {
  if (snap.registered != ((snap.revision % 3) != 0)) return false;
  if (snap.registered) {
    if (snap.address != std::string(17, static_cast<char>('0' + (snap.revision % 10)))) return false;
    if (snap.userId != static_cast<int>(snap.revision % 4)) return false;
    if (snap.credentialConfirmed != ((snap.revision % 5) != 0)) return false;
    if (snap.pendingPairing == snap.credentialConfirmed) return false;
  } else {
    if (!snap.address.empty() || snap.userId != 255) return false;
    if (snap.credentialConfirmed || snap.pendingPairing) return false;
  }
  if (snap.pollIntervalSec != (snap.revision % 1000)) return false;
  if (snap.persistentLink != ((snap.revision % 2) == 0)) return false;
  if (snap.cccdMode != static_cast<int>(snap.revision % 2)) return false;
  return true;
}

void testCopyAndReadSemantics() {
  eqivaRuntime::SnapshotState<TestSnapshot> state;
  TestSnapshot initial = state.copy();
  CHECK(initial.revision == 0);
  CHECK(!initial.registered);
  CHECK(!state.read([](const TestSnapshot &snap) { return snap.registered; }));

  state.update([](TestSnapshot &snap) { writeRevision(snap, 7); });
  const TestSnapshot snap = state.copy();
  CHECK(snap.revision == 7);
  CHECK(consistent(snap));
  CHECK(state.read([](const TestSnapshot &s) { return s.registered; }) == snap.registered);

  // A handed-out copy is isolated from the next write.
  state.update([](TestSnapshot &s) { writeRevision(s, 8); });
  CHECK(snap.revision == 7);
  CHECK(consistent(snap));
  const TestSnapshot after = state.copy();
  CHECK(after.revision == 8);
  CHECK(consistent(after));
}

void testConcurrentSnapshotAndSettingsUpdates() {
  eqivaRuntime::SnapshotState<TestSnapshot> state;
  state.update([](TestSnapshot &snap) { writeRevision(snap, 0); });
  constexpr int kWriters = 4;
  constexpr int kReaders = 4;
  constexpr int kIterations = 5000;
  std::atomic<int> ready{0};
  std::atomic<bool> go{false};
  std::atomic<bool> bad{false};
  std::atomic<bool> done{false};

  std::vector<std::thread> threads;
  threads.reserve(kWriters + kReaders);
  for (int t = 0; t < kWriters; ++t) {
    threads.emplace_back([&, t]() {
      ++ready;
      while (!go.load()) {
        std::this_thread::yield();
      }
      for (int i = 0; i < kIterations; ++i) {
        const uint32_t revision = static_cast<uint32_t>(t * kIterations + i + 1);
        state.update([&](TestSnapshot &snap) { writeRevision(snap, revision); });
      }
    });
  }
  for (int t = 0; t < kReaders; ++t) {
    threads.emplace_back([&]() {
      ++ready;
      while (!go.load()) {
        std::this_thread::yield();
      }
      while (!done.load()) {
        const TestSnapshot snap = state.copy();
        if (!consistent(snap)) {
          bad.store(true);
          break;
        }
        const bool registered =
            state.read([](const TestSnapshot &s) { return s.registered; });
        (void)registered;
      }
    });
  }

  while (ready.load() < kWriters + kReaders) {
    std::this_thread::yield();
  }
  go.store(true);
  for (int t = 0; t < kWriters; ++t) {
    threads[static_cast<size_t>(t)].join();
  }
  done.store(true);
  for (size_t t = static_cast<size_t>(kWriters); t < threads.size(); ++t) {
    threads[t].join();
  }
  CHECK(!bad.load());
  CHECK(consistent(state.copy()));
}

}  // namespace

int main() {
  testCopyAndReadSemantics();
  testConcurrentSnapshotAndSettingsUpdates();

  std::printf("eqiva_snapshot: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
