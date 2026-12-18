// Host tests for MqttStatusState (M4): copy-on-read status fields and the
// serialized last-state-payload publish decision, including a threaded stress
// run that is also built under ThreadSanitizer when EQIVA_HOST_TSAN=ON.

#include "MqttStatusState.hpp"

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

void testInitialAndCopySemantics() {
  MqttStatusState state;
  CHECK(!state.connected());
  CHECK(state.errorCode() == 0);
  CHECK(state.errorMessage().empty());
  CHECK(state.statePayload().empty());

  const MqttStatusState::Snapshot initial = state.snapshot();
  CHECK(!initial.connected);
  CHECK(initial.errorCode == 0);
  CHECK(initial.errorMessage.empty());

  state.setConnected(true);
  CHECK(state.connected());
  CHECK(state.snapshot().connected);

  state.setError(3, "Transport socket error");
  CHECK(state.errorCode() == 3);
  CHECK(state.errorMessage() == "Transport socket error");
  const MqttStatusState::Snapshot snap = state.snapshot();
  CHECK(snap.errorCode == 3);
  CHECK(snap.errorMessage == "Transport socket error");

  // Getters return copies: overwriting the state does not change values or
  // snapshots already handed to a reader.
  state.setError(1, "Connection refused");
  CHECK(snap.errorMessage == "Transport socket error");
  CHECK(snap.errorCode == 3);
  const std::string copied = state.errorMessage();
  state.setError(0, "");
  CHECK(copied == "Connection refused");
  CHECK(state.errorMessage().empty());
  CHECK(state.errorCode() == 0);
}

void testStatePublishDecision() {
  MqttStatusState state;
  std::vector<std::string> published;
  auto record = [&](const std::string &payload) { published.push_back(payload); };

  // First payload differs from the empty initial cache.
  CHECK(state.publishStateIfChanged("1", record));
  CHECK(published.size() == 1 && published.back() == "1");
  CHECK(state.statePayload() == "1");

  // Same payload again: no publish, no callback.
  CHECK(!state.publishStateIfChanged("1", record));
  CHECK(published.size() == 1);

  // Different payload publishes once.
  CHECK(state.publishStateIfChanged("3", record));
  CHECK(published.size() == 2 && published.back() == "3");
  CHECK(!state.publishStateIfChanged("3", record));

  // Unconditional publish rewrites the cache even when the value matches, as a
  // broker that just reconnected holds nothing.
  state.publishStateUnconditional("3", record);
  CHECK(published.size() == 3 && published.back() == "3");
  CHECK(!state.publishStateIfChanged("3", record));

  // Longer replacement via update, and unconditional empty payload.
  CHECK(state.publishStateIfChanged("255", record));
  CHECK(state.statePayload() == "255");
  state.publishStateUnconditional("", record);
  CHECK(published.size() == 5 && published.back().empty());
  CHECK(state.statePayload().empty());
  CHECK(state.publishStateIfChanged("0", record));
  CHECK(published.size() == 6 && published.back() == "0");
}

void testConcurrentReadersAndWriters() {
  MqttStatusState state;
  struct ErrorSample {
    uint8_t code;
    std::string message;
  };
  const std::vector<ErrorSample> errors = {
      {0, ""},
      {1, "Connection refused"},
      {2, "Transport socket error"},
      {3, std::string(2048, 'x')},
      {255, "Unknown MQTT error type: 7"},
  };
  const std::vector<std::string> states = {"", "0", "1", "3", "5"};

  const auto knownError = [&](const MqttStatusState::Snapshot &snap) {
    for (const ErrorSample &sample : errors) {
      if (snap.errorCode == sample.code && snap.errorMessage == sample.message) {
        return true;
      }
    }
    return false;
  };
  const auto knownCode = [&](uint8_t code) {
    for (const ErrorSample &sample : errors) {
      if (code == sample.code) {
        return true;
      }
    }
    return false;
  };
  const auto knownMessage = [&](const std::string &message) {
    for (const ErrorSample &sample : errors) {
      if (message == sample.message) {
        return true;
      }
    }
    return false;
  };
  const auto knownState = [&](const std::string &payload) {
    for (const std::string &candidate : states) {
      if (payload == candidate) {
        return true;
      }
    }
    return false;
  };

  constexpr int kWriters = 4;
  constexpr int kReaders = 4;
  constexpr int kIterations = 5000;
  std::atomic<int> ready{0};
  std::atomic<bool> go{false};
  std::atomic<bool> bad{false};
  std::atomic<int> publishes{0};

  std::vector<std::thread> threads;
  threads.reserve(kWriters + kReaders);
  for (int t = 0; t < kWriters; ++t) {
    threads.emplace_back([&, t]() {
      ++ready;
      while (!go.load()) {
        std::this_thread::yield();
      }
      for (int i = 0; i < kIterations; ++i) {
        const ErrorSample &sample = errors[(i + t) % errors.size()];
        state.setError(sample.code, sample.message);
        state.setConnected(((i + t) & 1) == 0);

        if (t == 0) {
          const std::string payload = states[(i / 2) % states.size()];
          state.publishStateIfChanged(payload, [&](const std::string &written) {
            if (written != payload) {
              bad.store(true);
            }
            ++publishes;
          });
        } else if (t == 1) {
          const std::string payload = states[(i + 1) % states.size()];
          state.publishStateUnconditional(payload, [&](const std::string &written) {
            if (written != payload) {
              bad.store(true);
            }
            ++publishes;
          });
        } else {
          const MqttStatusState::Snapshot snap = state.snapshot();
          if (!knownError(snap)) {
            bad.store(true);
          }
        }
      }
    });
  }
  for (int t = 0; t < kReaders; ++t) {
    threads.emplace_back([&, t]() {
      (void)t;
      ++ready;
      while (!go.load()) {
        std::this_thread::yield();
      }
      for (int i = 0; i < kIterations; ++i) {
        const MqttStatusState::Snapshot snap = state.snapshot();
        if (!knownError(snap)) {
          bad.store(true);
        }
        // Separate getters are allowed to observe different updates, but each
        // value must still be a whole, untorn sample.
        const std::string message = state.errorMessage();
        if (!knownMessage(message)) {
          bad.store(true);
        }
        const uint8_t code = state.errorCode();
        if (!knownCode(code)) {
          bad.store(true);
        }
        (void)state.connected();
        if (!knownState(state.statePayload())) {
          bad.store(true);
        }
      }
    });
  }

  while (ready.load() < kWriters + kReaders) {
    std::this_thread::yield();
  }
  go.store(true);
  for (std::thread &thread : threads) {
    thread.join();
  }

  CHECK(!bad.load());
  CHECK(publishes.load() > 0);
  CHECK(knownError(state.snapshot()));
  CHECK(knownState(state.statePayload()));
}

}  // namespace

int main() {
  testInitialAndCopySemantics();
  testStatePublishDecision();
  testConcurrentReadersAndWriters();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
