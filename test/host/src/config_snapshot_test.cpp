// Host tests for the config transaction helper (L17):
// copy-on-read snapshots, apply/persist/commit/publish ordering, failed saves
// leaving RAM and events untouched, and a threaded snapshot/update stress run
// that is also built under ThreadSanitizer when EQIVA_HOST_TSAN=ON.

#include "ConfigSnapshot.hpp"

#include <atomic>
#include <cstdio>
#include <map>
#include <mutex>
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

struct TestConfig {
  uint64_t revision = 0;
  std::string setupCode = "00000000";
  std::map<std::string, std::string> colors = {{"R", "0"}, {"G", "0"}, {"B", "0"}};
};

void applyRevision(TestConfig& candidate, uint64_t revision) {
  candidate.revision = revision;
  candidate.setupCode = "code-" + std::to_string(revision);
  candidate.colors["R"] = "R:" + std::to_string(revision);
  candidate.colors["G"] = "G:" + std::to_string(revision);
  candidate.colors["B"] = "B:" + std::to_string(revision);
}

bool consistent(const TestConfig& cfg) {
  const std::string rev = std::to_string(cfg.revision);
  if (cfg.setupCode != "code-" + rev) return false;
  if (cfg.colors.size() != 3) return false;
  return cfg.colors.at("R") == "R:" + rev &&
         cfg.colors.at("G") == "G:" + rev &&
         cfg.colors.at("B") == "B:" + rev;
}

void testSnapshotIsIsolatedCopy() {
  std::mutex mutex;
  TestConfig live;
  applyRevision(live, 1);

  const TestConfig snap = configtx::snapshot(mutex, live);
  applyRevision(live, 2);

  CHECK(snap.revision == 1);
  CHECK(snap.setupCode == "code-1");
  CHECK(snap.colors.at("R") == "R:1");
  CHECK(live.revision == 2);
  CHECK(live.setupCode == "code-2");
  CHECK(consistent(snap));
  CHECK(consistent(live));
}

void testSuccessOrderingAndPublishAfterCommit() {
  std::mutex mutex;
  TestConfig live;
  applyRevision(live, 5);

  std::vector<std::string> order;
  bool liveOldDuringPersist = false;
  bool liveNewDuringPublish = false;

  const bool ok = configtx::updateAndPublish(
      mutex,
      [&]() { return live; },
      [&](const TestConfig& next) {
        order.push_back("commit");
        live = next;
      },
      [&](TestConfig& candidate) {
        order.push_back("apply");
        applyRevision(candidate, 6);
        return true;
      },
      [&](TestConfig& candidate) {
        order.push_back("persist");
        // Persist runs before commit: the live state still has the old value.
        liveOldDuringPersist = (live.revision == 5);
        return candidate.revision == 6;
      },
      [&](const TestConfig& oldState, const TestConfig& newState) {
        order.push_back("publish");
        CHECK(oldState.revision == 5);
        CHECK(newState.revision == 6);
        const TestConfig observed = configtx::snapshot(mutex, live);
        liveNewDuringPublish = (observed.revision == 6 && consistent(observed));
      });
  CHECK(ok);
  CHECK(liveOldDuringPersist);
  CHECK(liveNewDuringPublish);
  CHECK((order == std::vector<std::string>{"apply", "persist", "commit", "publish"}));
  CHECK(consistent(live));
  CHECK(live.revision == 6);
}

void testRejectedAndFailedUpdatesLeaveStateAndEventsAlone() {
  std::mutex mutex;
  TestConfig live;
  applyRevision(live, 7);

  int applyCalls = 0;
  int persistCalls = 0;
  int commitCalls = 0;
  int publishCalls = 0;

  // Apply/validation rejects the candidate.
  bool ok = configtx::updateAndPublish(
      mutex,
      [&]() { return live; },
      [&](const TestConfig& next) {
        ++commitCalls;
        live = next;
      },
      [&](TestConfig& candidate) {
        ++applyCalls;
        applyRevision(candidate, 8);
        return false;
      },
      [&](TestConfig&) {
        ++persistCalls;
        return true;
      },
      [&](const TestConfig&, const TestConfig&) { ++publishCalls; });
  CHECK(!ok);
  CHECK(applyCalls == 1);
  CHECK(persistCalls == 0);
  CHECK(commitCalls == 0);
  CHECK(publishCalls == 0);
  CHECK(live.revision == 7);
  CHECK(live.setupCode == "code-7");

  // Apply passes, NVS persistence fails.
  ok = configtx::updateAndPublish(
      mutex,
      [&]() { return live; },
      [&](const TestConfig& next) {
        ++commitCalls;
        live = next;
      },
      [&](TestConfig& candidate) {
        ++applyCalls;
        applyRevision(candidate, 8);
        return true;
      },
      [&](TestConfig&) {
        ++persistCalls;
        return false;
      },
      [&](const TestConfig&, const TestConfig&) { ++publishCalls; });
  CHECK(!ok);
  CHECK(applyCalls == 2);
  CHECK(persistCalls == 1);
  CHECK(commitCalls == 0);
  CHECK(publishCalls == 0);
  CHECK(live.revision == 7);
  CHECK(live.setupCode == "code-7");
  CHECK(consistent(live));

  // A later successful update still works after failures.
  ok = configtx::updateAndPublish(
      mutex,
      [&]() { return live; },
      [&](const TestConfig& next) {
        ++commitCalls;
        live = next;
      },
      [&](TestConfig& candidate) {
        ++applyCalls;
        applyRevision(candidate, 9);
        return true;
      },
      [&](TestConfig&) {
        ++persistCalls;
        return true;
      },
      [&](const TestConfig&, const TestConfig&) { ++publishCalls; });
  CHECK(ok);
  CHECK(commitCalls == 1);
  CHECK(publishCalls == 1);
  CHECK(live.revision == 9);
  CHECK(consistent(live));
}

void testConcurrentSnapshotsAndUpdates() {
  std::mutex mutex;
  TestConfig live;

  constexpr int kWriterThreads = 4;
  constexpr int kUpdatesPerWriter = 500;
  constexpr int kReaderThreads = 4;

  std::atomic<int> successes{0};
  std::atomic<int> publishes{0};
  std::atomic<bool> done{false};
  std::atomic<int> tornReads{0};
  std::vector<std::thread> threads;

  for (int w = 0; w < kWriterThreads; ++w) {
    threads.emplace_back([&, w]() {
      for (int i = 0; i < kUpdatesPerWriter; ++i) {
        const bool failPersist = ((i + w) % 11 == 0);
        const bool ok = configtx::updateAndPublish(
            mutex,
            [&]() { return live; },
            [&](const TestConfig& next) { live = next; },
            [&](TestConfig& candidate) {
              applyRevision(candidate, candidate.revision + 1);
              return true;
            },
            [&](TestConfig&) { return !failPersist; },
            [&](const TestConfig&, const TestConfig&) { publishes.fetch_add(1); });
        if (ok) successes.fetch_add(1);
      }
    });
  }
  for (int r = 0; r < kReaderThreads; ++r) {
    threads.emplace_back([&]() {
      while (!done.load()) {
        const TestConfig snap = configtx::snapshot(mutex, live);
        if (!consistent(snap)) tornReads.fetch_add(1);
      }
    });
  }

  for (int w = 0; w < kWriterThreads; ++w) {
    threads[w].join();
  }
  done.store(true);
  for (int r = 0; r < kReaderThreads; ++r) {
    threads[kWriterThreads + r].join();
  }

  const int totalUpdates = kWriterThreads * kUpdatesPerWriter;
  int expectedSuccesses = 0;
  for (int w = 0; w < kWriterThreads; ++w) {
    for (int i = 0; i < kUpdatesPerWriter; ++i) {
      if ((i + w) % 11 != 0) ++expectedSuccesses;
    }
  }
  CHECK(successes.load() == expectedSuccesses);
  CHECK(publishes.load() == expectedSuccesses);
  CHECK(tornReads.load() == 0);
  // Serialized read-modify-write means no successful increment was lost even
  // though failed saves were interleaved.
  CHECK(live.revision == static_cast<uint64_t>(expectedSuccesses));
  CHECK(consistent(live));
  (void)totalUpdates;
}

}  // namespace

int main() {
  testSnapshotIsIsolatedCopy();
  testSuccessOrderingAndPublishAfterCommit();
  testRejectedAndFailedUpdatesLeaveStateAndEventsAlone();
  testConcurrentSnapshotsAndUpdates();
  std::printf("config_snapshot_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
