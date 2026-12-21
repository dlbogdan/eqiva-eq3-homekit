// Fake-NVS (write-through, like real ESP-IDF NVS) fault-injection tests for
// EqivaStore (L5): every public mutation writes one fixed-size blob, so a
// failed nvs_set_blob() leaves the previous blob and the RAM state agreeing
// after a simulated reboot. Replacement compaction must never drop the last
// working credential until its replacement is durable.

#include "EqivaStore.hpp"
#include "nvs.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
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

std::array<uint8_t, 6> address(uint8_t last) {
  return {0x10, 0x20, 0x30, 0x40, 0x50, last};
}

eqiva::AesKey keyWith(uint8_t seed) {
  eqiva::AesKey key{};
  for (size_t i = 0; i < key.size(); ++i) key[i] = static_cast<uint8_t>(seed + i);
  return key;
}

EqivaStore::LockRecord pendingRecord(uint8_t addrLast, uint8_t keySeed, uint8_t userId = 255) {
  EqivaStore::LockRecord record{};
  record.address = address(addrLast);
  record.userKey = keyWith(keySeed);
  record.userId = userId;
  record.flags = EqivaStore::LockRecord::HasAddress | EqivaStore::LockRecord::HasUserKey |
                 EqivaStore::LockRecord::Pending;
  return record;
}

bool recordEquals(const EqivaStore::LockRecord &a, const EqivaStore::LockRecord &b) {
  return a.magic == b.magic && a.version == b.version && a.address == b.address &&
         a.userKey == b.userKey && a.serial == b.serial && a.name == b.name &&
         a.userId == b.userId && a.flags == b.flags && a.reserved == b.reserved;
}

// Create a store with one confirmed lock in slot 0.
void seedConfirmed(EqivaStore &store, uint8_t addrLast, uint8_t keySeed, uint8_t userId) {
  CHECK(store.begin());
  EqivaStore::LockRecord staged = pendingRecord(addrLast, keySeed);
  size_t index = 99;
  CHECK(store.stagePending(staged, index));
  CHECK(index == 0);
  eqiva::Credentials credentials;
  credentials.userKey = keyWith(keySeed);
  credentials.userId = userId;
  credentials.hasUserKey = true;
  CHECK(store.commit(index, credentials, "old"));
}

void checkReloadMatches(const EqivaStore &store) {
  EqivaStore reloaded;
  CHECK(reloaded.begin());
  CHECK(reloaded.lockCount() == store.lockCount());
  const size_t n = store.lockCount();
  for (size_t i = 0; i < n; ++i) {
    EqivaStore::LockRecord live{};
    EqivaStore::LockRecord disk{};
    const bool a = store.lock(i, live);
    const bool b = reloaded.lock(i, disk);
    CHECK(a == b);
    if (a && b) CHECK(recordEquals(live, disk));
  }
  CHECK(reloaded.settings().pollIntervalSec == store.settings().pollIntervalSec);
  CHECK(reloaded.settings().autoActuation == store.settings().autoActuation);
  CHECK(reloaded.settings().persistentLink == store.settings().persistentLink);
}

// Run `operation` with a failure injected at each individual NVS set / erase /
// call in turn; after every failure the store and a fresh reload must still
// hold the same old state, and the old confirmed credential must work.
template <typename Setup, typename Operation, typename CheckOld>
void sweepFailures(Setup setup, int setCalls, int eraseCalls,
                   Operation operation, CheckOld checkOld, const char *label) {
  for (int call = 1; call <= setCalls; ++call) {
    fake_nvs::reset();
    EqivaStore store;
    setup(store);
    fake_nvs::reset_counters();
    fake_nvs::fail_set_call(call);
    CHECK(!operation(store));
    checkOld(store);
    checkReloadMatches(store);
    if (g_failures != 0) std::fprintf(stderr, "  while sweeping %s set #%d\n", label, call);
  }
  for (int call = 1; call <= eraseCalls; ++call) {
    fake_nvs::reset();
    EqivaStore store;
    setup(store);
    fake_nvs::reset_counters();
    fake_nvs::fail_erase_call(call);
    CHECK(!operation(store));
    checkOld(store);
    checkReloadMatches(store);
    if (g_failures != 0) std::fprintf(stderr, "  while sweeping %s erase #%d\n", label, call);
  }
}

void testStagePendingFailureMatrix() {
  auto setup = [](EqivaStore &store) { seedConfirmed(store, 1, 0x11, 1); };
  auto oldState = [](EqivaStore &store) {
    CHECK(store.lockCount() == 1);
    EqivaStore::LockRecord out{};
    CHECK(store.lock(0, out));
    CHECK(out.address == address(1));
    CHECK(out.userKey == keyWith(0x11));
    CHECK(!store.lock(1, out));
  };
  // Reference success: one single-blob write.
  {
    fake_nvs::reset();
    EqivaStore store;
    setup(store);
    EqivaStore::LockRecord staged = pendingRecord(2, 0x22);
    size_t index = 99;
    CHECK(store.stagePending(staged, index));
    CHECK(index == 1);
    CHECK(store.lockCount() == 2);
    checkReloadMatches(store);
  }
  sweepFailures([](EqivaStore &store) { seedConfirmed(store, 1, 0x11, 1); },
                1, 0,
                [](EqivaStore &store) {
                  EqivaStore::LockRecord staged = pendingRecord(2, 0x22);
                  size_t index = 99;
                  return store.stagePending(staged, index);
                },
                oldState, "stagePending");
}

void testCommitWithReplacementFailureMatrix() {
  // Slot 0: confirmed old credential for address 1.
  // Slot 1: pending replacement for the same address (different key/user).
  auto setup = [](EqivaStore &store) {
    seedConfirmed(store, 1, 0x11, 1);
    EqivaStore::LockRecord staged = pendingRecord(1, 0x22, 255);
    size_t index = 99;
    CHECK(store.stagePending(staged, index));
    CHECK(index == 1);
  };
  auto oldState = [](EqivaStore &store) {
    CHECK(store.lockCount() == 2);
    EqivaStore::LockRecord a{};
    EqivaStore::LockRecord b{};
    CHECK(store.lock(0, a));
    CHECK(store.lock(1, b));
    CHECK(a.address == address(1));
    CHECK(a.userKey == keyWith(0x11));
    CHECK(!a.pending());
    CHECK(b.address == address(1));
    CHECK(b.userKey == keyWith(0x22));
    CHECK(b.pending());
    EqivaStore::LockRecord primary{};
    CHECK(store.primary(primary));
    CHECK(primary.userKey == keyWith(0x11));
  };

  // Reference success: the replacement becomes the only record for the address.
  {
    fake_nvs::reset();
    EqivaStore store;
    setup(store);
    eqiva::Credentials replacement;
    replacement.userKey = keyWith(0x33);
    replacement.userId = 7;
    replacement.hasUserKey = true;
    CHECK(store.commit(1, replacement, "new"));
    CHECK(store.lockCount() == 1);
    EqivaStore::LockRecord out{};
    CHECK(store.lock(0, out));
    CHECK(out.address == address(1));
    CHECK(out.userKey == keyWith(0x33));
    CHECK(out.userId == 7);
    CHECK(!out.pending());
    CHECK(store.primary(out));
    CHECK(out.userKey == keyWith(0x33));
    checkReloadMatches(store);
  }

  // The replacement and compaction are one single-blob write.
  sweepFailures([](EqivaStore &store) {
                  seedConfirmed(store, 1, 0x11, 1);
                  EqivaStore::LockRecord staged = pendingRecord(1, 0x22, 255);
                  size_t index = 99;
                  CHECK(store.stagePending(staged, index));
                },
                1, 0,
                [](EqivaStore &store) {
                  eqiva::Credentials replacement;
                  replacement.userKey = keyWith(0x33);
                  replacement.userId = 7;
                  replacement.hasUserKey = true;
                  return store.commit(1, replacement, "new");
                },
                oldState, "commit replacement");
}

void testCommitWithoutReplacementFailureMatrix() {
  auto oldState = [](EqivaStore &store) {
    CHECK(store.lockCount() == 2);
    EqivaStore::LockRecord a{};
    EqivaStore::LockRecord b{};
    CHECK(store.lock(0, a));
    CHECK(store.lock(1, b));
    CHECK(a.address == address(1) && !a.pending());
    CHECK(b.address == address(2) && b.pending());
  };
  sweepFailures([](EqivaStore &store) {
                  seedConfirmed(store, 1, 0x11, 1);
                  EqivaStore::LockRecord staged = pendingRecord(2, 0x22, 255);
                  size_t index = 99;
                  CHECK(store.stagePending(staged, index));
                },
                1, 0,
                [](EqivaStore &store) {
                  eqiva::Credentials creds;
                  creds.userKey = keyWith(0x33);
                  creds.userId = 2;
                  creds.hasUserKey = true;
                  return store.commit(1, creds, "second");
                },
                oldState, "commit plain");
}

void testDiscardCompactionFailureMatrix() {
  // Discard slot 0 so slot 1 moves to slot 0; failures must keep the old A+B.
  auto setup = [](EqivaStore &store) {
    seedConfirmed(store, 1, 0x11, 1);
    EqivaStore::LockRecord staged = pendingRecord(2, 0x22, 255);
    size_t index = 99;
    CHECK(store.stagePending(staged, index));
    CHECK(index == 1);
  };
  auto oldState = [](EqivaStore &store) {
    CHECK(store.lockCount() == 2);
    EqivaStore::LockRecord a{};
    EqivaStore::LockRecord b{};
    CHECK(store.lock(0, a));
    CHECK(store.lock(1, b));
    CHECK(a.address == address(1) && !a.pending());
    CHECK(b.address == address(2) && b.pending());
  };
  // Reference success: A removed, B moves to slot 0 and stays pending.
  {
    fake_nvs::reset();
    EqivaStore store;
    setup(store);
    CHECK(store.discard(0));
    CHECK(store.lockCount() == 1);
    EqivaStore::LockRecord out{};
    CHECK(store.lock(0, out));
    CHECK(out.address == address(2));
    CHECK(out.pending());
    checkReloadMatches(store);
  }
  // The cleared slot and compaction are one single-blob write.
  sweepFailures([](EqivaStore &store) {
                  seedConfirmed(store, 1, 0x11, 1);
                  EqivaStore::LockRecord staged = pendingRecord(2, 0x22, 255);
                  size_t index = 99;
                  CHECK(store.stagePending(staged, index));
                },
                1, 0,
                [](EqivaStore &store) { return store.discard(0); },
                oldState, "discard compaction");
}

void testRemoveCompactionFailureMatrix() {
  auto setup = [](EqivaStore &store) {
    seedConfirmed(store, 1, 0x11, 1);
    EqivaStore::LockRecord staged = pendingRecord(2, 0x22, 255);
    size_t index = 99;
    CHECK(store.stagePending(staged, index));
    eqiva::Credentials creds;
    creds.userKey = keyWith(0x22);
    creds.userId = 2;
    creds.hasUserKey = true;
    CHECK(store.commit(1, creds, "B"));
  };
  auto oldState = [](EqivaStore &store) {
    CHECK(store.lockCount() == 2);
    EqivaStore::LockRecord a{};
    EqivaStore::LockRecord b{};
    CHECK(store.lock(0, a));
    CHECK(store.lock(1, b));
    CHECK(a.address == address(1) && !a.pending());
    CHECK(b.address == address(2) && !b.pending());
    CHECK(store.primary(a));
    CHECK(a.address == address(1));
  };
  {
    fake_nvs::reset();
    EqivaStore store;
    setup(store);
    CHECK(store.remove(0));
    CHECK(store.lockCount() == 1);
    EqivaStore::LockRecord out{};
    CHECK(store.lock(0, out));
    CHECK(out.address == address(2));
    checkReloadMatches(store);
  }
  sweepFailures([](EqivaStore &store) {
                  seedConfirmed(store, 1, 0x11, 1);
                  EqivaStore::LockRecord staged = pendingRecord(2, 0x22, 255);
                  size_t index = 99;
                  CHECK(store.stagePending(staged, index));
                  eqiva::Credentials creds;
                  creds.userKey = keyWith(0x22);
                  creds.userId = 2;
                  creds.hasUserKey = true;
                  CHECK(store.commit(1, creds, "B"));
                },
                1, 0,
                [](EqivaStore &store) { return store.remove(0); },
                oldState, "remove compaction");
}

void testSaveSettingsFailureMatrix() {
  auto oldState = [](EqivaStore &store) {
    CHECK(store.settings().pollIntervalSec == 300);
    checkReloadMatches(store);
  };
  {
    fake_nvs::reset();
    EqivaStore store;
    CHECK(store.begin());
    CHECK(store.settings().persistentLink == 0);
    EqivaStore::Settings changed;
    changed.pollIntervalSec = 42;
    changed.persistentLink = 1;
    CHECK(store.saveSettings(changed));
    CHECK(store.settings().pollIntervalSec == 42);
    CHECK(store.settings().persistentLink == 1);
    checkReloadMatches(store);
  }
  sweepFailures([](EqivaStore &store) { CHECK(store.begin()); },
                1, 0,
                [](EqivaStore &store) {
                  EqivaStore::Settings changed;
                  changed.pollIntervalSec = 42;
                  return store.saveSettings(changed);
                },
                oldState, "saveSettings");
}

void testLegacyLayoutMigratesOnce() {
  fake_nvs::reset();
  nvs_handle_t h = 0;
  CHECK(nvs_open("eqiva_locks", NVS_READWRITE, &h) == ESP_OK);
  EqivaStore::LockRecord old{};
  old.address = address(7);
  old.userKey = keyWith(0x44);
  old.userId = 3;
  old.flags = EqivaStore::LockRecord::HasAddress | EqivaStore::LockRecord::HasUserKey;
  CHECK(nvs_set_blob(h, "r0", &old, sizeof(old)) == ESP_OK);
  const uint8_t count = 1;
  CHECK(nvs_set_u8(h, "cnt", count) == ESP_OK);
  nvs_close(h);

  {
    EqivaStore store;
    CHECK(store.begin());
    CHECK(store.lockCount() == 1);
    EqivaStore::LockRecord out{};
    CHECK(store.lock(0, out));
    CHECK(recordEquals(out, old));
    // The first load persisted the new single-blob layout.
    CHECK(nvs_open("eqiva_locks", NVS_READONLY, &h) == ESP_OK);
    size_t len = 0;
    CHECK(nvs_get_blob(h, "locks", nullptr, &len) == ESP_OK);
    CHECK(len > 0);
    nvs_close(h);
  }
  EqivaStore reloaded;
  CHECK(reloaded.begin());
  CHECK(reloaded.lockCount() == 1);
  EqivaStore::LockRecord out{};
  CHECK(reloaded.lock(0, out));
  CHECK(recordEquals(out, old));
  CHECK(reloaded.remove(0));
  EqivaStore after;
  CHECK(after.begin());
  CHECK(after.lockCount() == 0);
}

}  // namespace

int main() {
  testStagePendingFailureMatrix();
  testCommitWithReplacementFailureMatrix();
  testCommitWithoutReplacementFailureMatrix();
  testDiscardCompactionFailureMatrix();
  testRemoveCompactionFailureMatrix();
  testSaveSettingsFailureMatrix();
  testLegacyLayoutMigratesOnce();
  std::printf("eqiva_store_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
