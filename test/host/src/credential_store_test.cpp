// Host tests for NvsCredentialStore (M2/M3) using the fake NVS backend in
// test/host/fake_idf/nvs.h and the real ReaderDataManager.cpp.
//
// Guards:
//  - copy-on-read snapshots, persistence round-trip and simulated reboots;
//  - transactional eraseReaderKey()/deleteAllReaderData() on NVS failures;
//  - serialized save() (a slow older save cannot overwrite a newer state);
//  - SnapshotCredentialStore session merge/commit and failure rollback;
//  - concurrent provision/add/remove/erase/delete/save/snapshot under TSan.

#include "ReaderDataManager.hpp"
#include "SnapshotCredentialStore.hpp"
#include "app_event_loop.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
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

ddk::ReaderIdentity make_identity() {
  ddk::ReaderIdentity identity;
  identity.private_key.assign(32, 0x11);
  identity.public_key.assign(65, 0x22);
  identity.public_key_x.assign(32, 0x33);
  identity.group_identifier.assign(8, 0x44);
  identity.sub_identifier.assign(16, 0x55);
  return identity;
}

ddk::Issuer make_issuer(std::vector<uint8_t> id, uint8_t seed) {
  ddk::Issuer issuer;
  issuer.id = std::move(id);
  issuer.public_key.assign(32, seed);
  ddk::Endpoint endpoint;
  endpoint.id = {seed, 0xE1};
  endpoint.public_key.assign(65, seed);
  endpoint.public_key_x.assign(32, seed);
  endpoint.persistent_key.assign(16, seed);
  issuer.endpoints.push_back(std::move(endpoint));
  return issuer;
}

const ddk::Issuer* find_issuer(const std::vector<ddk::Issuer>& issuers,
                               const std::vector<uint8_t>& id) {
  for (const auto& issuer : issuers) {
    if (issuer.id == id) return &issuer;
  }
  return nullptr;
}

bool identity_equal(const ddk::ReaderIdentity& a, const ddk::ReaderIdentity& b) {
  return a.private_key == b.private_key &&
         a.public_key == b.public_key &&
         a.public_key_x == b.public_key_x &&
         a.group_identifier == b.group_identifier &&
         a.sub_identifier == b.sub_identifier &&
         a.certificate == b.certificate;
}

bool endpoint_equal(const ddk::Endpoint& a, const ddk::Endpoint& b) {
  return a.id == b.id &&
         a.public_key == b.public_key &&
         a.public_key_x == b.public_key_x &&
         a.persistent_key == b.persistent_key &&
         a.used_at == b.used_at &&
         a.counter == b.counter &&
         a.key_type == b.key_type &&
         a.aliro.key_slot == b.aliro.key_slot &&
         a.aliro.signaling_bitmask == b.aliro.signaling_bitmask &&
         a.aliro.credential_signed_timestamp == b.aliro.credential_signed_timestamp &&
         a.aliro.revocation_signed_timestamp == b.aliro.revocation_signed_timestamp &&
         a.aliro.documents == b.aliro.documents &&
         a.aliro.last_flow == b.aliro.last_flow;
}

bool issuer_equal(const ddk::Issuer& a, const ddk::Issuer& b) {
  if (a.id != b.id || a.public_key != b.public_key ||
      a.public_key_x != b.public_key_x ||
      a.endpoints.size() != b.endpoints.size()) {
    return false;
  }
  for (size_t i = 0; i < a.endpoints.size(); ++i) {
    if (!endpoint_equal(a.endpoints[i], b.endpoints[i])) return false;
  }
  return true;
}

bool snapshot_equal(const NvsCredentialStore::Snapshot& a,
                    const NvsCredentialStore::Snapshot& b) {
  if (!identity_equal(a.identity, b.identity) ||
      a.issuers.size() != b.issuers.size()) {
    return false;
  }
  for (size_t i = 0; i < a.issuers.size(); ++i) {
    if (!issuer_equal(a.issuers[i], b.issuers[i])) return false;
  }
  return true;
}

void test_roundtrip_and_erase_key() {
  fake_nvs::reset();
  const auto identity = make_identity();
  const auto issuer = make_issuer({0x01, 0x02}, 0x66);
  auto storedIssuer = issuer;
  storedIssuer.endpoints.clear();  // addIssuerIfNotExists stores the issuer only

  {
    NvsCredentialStore store;
    CHECK(store.begin());
    CHECK(store.provision_identity(identity));
    CHECK(!store.provision_identity(make_identity()));  // already provisioned
    CHECK(store.addIssuerIfNotExists(issuer.id, issuer.public_key.data()));
    CHECK(!store.addIssuerIfNotExists(issuer.id, issuer.public_key.data()));
    CHECK(store.save());
  }

  NvsCredentialStore reloaded;
  CHECK(reloaded.begin());
  auto snap = reloaded.snapshot();
  CHECK(identity_equal(snap.identity, identity));
  CHECK(snap.issuers.size() == 1);
  CHECK(snap.issuers.size() == 1 && issuer_equal(snap.issuers[0], storedIssuer));

  // Copy-on-read: a snapshot stays intact after the live store is mutated.
  const auto copy = reloaded.snapshot();
  CHECK(reloaded.eraseReaderKey());
  CHECK(reloaded.deleteAllReaderData());
  CHECK(identity_equal(copy.identity, identity));
  CHECK(copy.issuers.size() == 1);
}

void test_erase_key_persists_without_key_material() {
  fake_nvs::reset();
  const auto identity = make_identity();
  const auto issuer = make_issuer({0x09, 0x08}, 0x77);
  auto storedIssuer = issuer;
  storedIssuer.endpoints.clear();

  {
    NvsCredentialStore store;
    CHECK(store.begin());
    CHECK(store.provision_identity(identity));
    CHECK(store.addIssuerIfNotExists(issuer.id, issuer.public_key.data()));
    CHECK(store.save());
    CHECK(store.eraseReaderKey());
    const auto snap = store.snapshot();
    CHECK(snap.identity.private_key.empty());
    CHECK(snap.identity.public_key.empty());
    CHECK(snap.identity.public_key_x.empty());
    CHECK(snap.identity.group_identifier.empty());
    CHECK(snap.identity.sub_identifier.empty());
    CHECK(snap.issuers.size() == 1);
    CHECK(snap.issuers.size() == 1 && issuer_equal(snap.issuers[0], storedIssuer));
  }

  // Simulated reboot: no reader key material survives, issuers do.
  NvsCredentialStore reloaded;
  CHECK(reloaded.begin());
  const auto snap = reloaded.snapshot();
  CHECK(snap.identity.private_key.empty());
  CHECK(snap.identity.public_key.empty());
  CHECK(snap.identity.public_key_x.empty());
  CHECK(snap.identity.group_identifier.empty());
  CHECK(snap.identity.sub_identifier.empty());
  CHECK(snap.issuers.size() == 1);
  CHECK(snap.issuers.size() == 1 && issuer_equal(snap.issuers[0], storedIssuer));
}

void test_failure_paths_leave_ram_and_nvs_consistent() {
  fake_nvs::reset();
  const auto identity = make_identity();
  const auto issuer = make_issuer({0x0A, 0x0B}, 0x88);
  auto storedIssuer = issuer;
  storedIssuer.endpoints.clear();
  const int events_before = FakeEventLoop::publish_count;

  {
    NvsCredentialStore store;
    CHECK(store.begin());
    CHECK(store.provision_identity(identity));
    CHECK(store.addIssuerIfNotExists(issuer.id, issuer.public_key.data()));
    CHECK(store.save());

    fake_nvs::fail_next_set();
    CHECK(!store.save());
    fake_nvs::fail_next_commit();
    CHECK(!store.save());

    fake_nvs::fail_next_set();
    CHECK(!store.eraseReaderKey());
    auto snap = store.snapshot();
    CHECK(identity_equal(snap.identity, identity));
    fake_nvs::fail_next_commit();
    CHECK(!store.eraseReaderKey());
    snap = store.snapshot();
    CHECK(identity_equal(snap.identity, identity));

    fake_nvs::fail_next_erase();
    CHECK(!store.deleteAllReaderData());
    snap = store.snapshot();
    CHECK(identity_equal(snap.identity, identity));
    CHECK(snap.issuers.size() == 1);
    fake_nvs::fail_next_commit();
    CHECK(!store.deleteAllReaderData());
    snap = store.snapshot();
    CHECK(identity_equal(snap.identity, identity));
    CHECK(snap.issuers.size() == 1);

    // Reload over the same backing map sees the last successful save.
    NvsCredentialStore reloaded;
    CHECK(reloaded.begin());
    const auto persisted = reloaded.snapshot();
    CHECK(identity_equal(persisted.identity, identity));
    CHECK(persisted.issuers.size() == 1);
    CHECK(persisted.issuers.size() == 1 &&
          issuer_equal(persisted.issuers[0], storedIssuer));

    CHECK(store.eraseReaderKey());
    snap = store.snapshot();
    CHECK(snap.identity.private_key.empty());
    CHECK(snap.issuers.size() == 1);
    CHECK(store.deleteAllReaderData());
    snap = store.snapshot();
    CHECK(snap.identity.private_key.empty());
    CHECK(snap.issuers.empty());
  }
  CHECK(FakeEventLoop::publish_count == events_before + 1);

  NvsCredentialStore reloaded;
  CHECK(reloaded.begin());
  const auto snap = reloaded.snapshot();
  CHECK(snap.identity.private_key.empty());
  CHECK(snap.issuers.empty());
}

void test_session_snapshot_commit_and_rollback() {
  fake_nvs::reset();
  const auto identity = make_identity();
  const auto issuer = make_issuer({0x0C, 0x0D}, 0x99);

  {
    NvsCredentialStore store;
    CHECK(store.begin());
    CHECK(store.provision_identity(identity));
    CHECK(store.addIssuerIfNotExists(issuer.id, issuer.public_key.data()));
    CHECK(store.save());
    {
      // Seed the initial endpoint into the live store through a session commit.
      SnapshotCredentialStore seed(store);
      seed.issuers()[0].endpoints.push_back(issuer.endpoints[0]);
      CHECK(seed.save());
    }

    SnapshotCredentialStore session(store);
    // The session view is a copy: live deletion does not invalidate it.
    auto issued = session.issuers();
    CHECK(issued.size() == 1);
    ddk::Endpoint added;
    added.id = {0xAA, 0xBB};
    added.public_key.assign(65, 0xAB);
    added.public_key_x.assign(32, 0xCD);
    added.persistent_key.assign(16, 0xEF);
    issued[0].endpoints.push_back(added);
    issued[0].endpoints[0].persistent_key.assign(16, 0x5A);
    issued[0].endpoints[0].aliro.key_slot.assign(8, 0x42);
    issued[0].endpoints[0].aliro.last_flow = ddk::kFlowSTANDARD;

    fake_nvs::fail_next_commit();
    CHECK(!session.save());
    auto before = store.snapshot();
    CHECK(before.issuers.size() == 1);
    CHECK(before.issuers[0].endpoints.size() == 1);
    CHECK(before.issuers[0].endpoints[0].persistent_key ==
          std::vector<uint8_t>(16, 0x99));

    // Retry succeeds and persists additions/updates.
    CHECK(session.save());
    auto after = store.snapshot();
    CHECK(after.issuers.size() == 1);
    CHECK(after.issuers[0].endpoints.size() == 2);
    CHECK(after.issuers[0].endpoints[0].persistent_key ==
          std::vector<uint8_t>(16, 0x5A));
    CHECK(after.issuers[0].endpoints[0].aliro.key_slot ==
          std::vector<uint8_t>(8, 0x42));
    CHECK(after.issuers[0].endpoints[0].aliro.last_flow == ddk::kFlowSTANDARD);
    CHECK((after.issuers[0].endpoints[1].id == std::vector<uint8_t>{0xAA, 0xBB}));
  }

  NvsCredentialStore reloaded;
  CHECK(reloaded.begin());
  const auto snap = reloaded.snapshot();
  CHECK(snap.issuers.size() == 1);
  CHECK(snap.issuers.size() == 1 && snap.issuers[0].endpoints.size() == 2);
}

void test_session_removal_preserves_concurrent_issuer_changes() {
  fake_nvs::reset();
  const auto identity = make_identity();
  const auto issuer_a = make_issuer({0x0D, 0x01}, 0xC1);
  const auto issuer_b = make_issuer({0x0D, 0x02}, 0xD2);
  const auto issuer_c = make_issuer({0x0D, 0x03}, 0xE3);

  NvsCredentialStore store;
  CHECK(store.begin());
  CHECK(store.provision_identity(identity));
  CHECK(store.addIssuerIfNotExists(issuer_a.id, issuer_a.public_key.data()));
  {
    SnapshotCredentialStore seed(store);
    seed.issuers()[0].endpoints.push_back(issuer_a.endpoints[0]);
    seed.issuers()[0].endpoints.push_back(issuer_b.endpoints[0]);
    CHECK(seed.save());
  }
  CHECK(store.addIssuerIfNotExists(issuer_b.id, issuer_b.public_key.data()));
  CHECK(store.save());

  // Session snapshot sees A + endpoint1 and B. Meanwhile another task adds C.
  SnapshotCredentialStore session(store);
  auto issued = session.issuers();
  size_t a_index = issued.size();
  for (size_t i = 0; i < issued.size(); ++i) {
    if (issued[i].id == issuer_a.id) a_index = i;
  }
  CHECK(a_index < issued.size());
  if (a_index < issued.size()) {
    CHECK(issued[a_index].endpoints.size() == 2);
    // Remove the second endpoint from the session view and commit.
    issued[a_index].endpoints.erase(issued[a_index].endpoints.begin() + 1);
  }
  CHECK(store.addIssuerIfNotExists(issuer_c.id, issuer_c.public_key.data()));
  CHECK(session.save());

  const auto merged = store.snapshot();
  CHECK(find_issuer(merged.issuers, issuer_a.id) != nullptr);
  CHECK(find_issuer(merged.issuers, issuer_b.id) != nullptr);
  // Concurrently added issuer is preserved.
  CHECK(find_issuer(merged.issuers, issuer_c.id) != nullptr);
  const auto* live_a = find_issuer(merged.issuers, issuer_a.id);
  CHECK(live_a != nullptr && live_a->endpoints.size() == 1);
  CHECK(live_a != nullptr &&
        live_a->endpoints[0].id == issuer_a.endpoints[0].id);

  NvsCredentialStore reloaded;
  CHECK(reloaded.begin());
  const auto persisted = reloaded.snapshot();
  CHECK(snapshot_equal(merged, persisted));
}

void test_slow_save_cannot_clobber_newer_state() {
  fake_nvs::reset();
  const auto identity = make_identity();
  const auto issuer_a = make_issuer({0x0E, 0x01}, 0xA1);
  const auto issuer_b = make_issuer({0x0E, 0x02}, 0xB2);

  {
    NvsCredentialStore store;
    CHECK(store.begin());
    CHECK(store.provision_identity(identity));
    CHECK(store.addIssuerIfNotExists(issuer_a.id, issuer_a.public_key.data()));
    CHECK(store.save());

    fake_nvs::delay_next_set_ms(150);
    std::atomic<bool> save_a_ok{false};
    std::thread save_a([&] { save_a_ok.store(store.save()); });

    // Wait until the first save is inside nvs_set_blob (holding the store lock
    // in the fixed version, after packing only in the old version).
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(2);
    while (!fake_nvs::backend().set_in_progress.load() &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(fake_nvs::backend().set_in_progress.load());

    std::atomic<bool> added_b{false};
    std::atomic<bool> save_b_ok{false};
    std::thread save_b([&] {
      added_b.store(store.addIssuerIfNotExists(
          issuer_b.id, issuer_b.public_key.data()));
      save_b_ok.store(store.save());
    });

    save_a.join();
    save_b.join();
    CHECK(save_a_ok.load());
    CHECK(added_b.load());
    CHECK(save_b_ok.load());

    const auto live = store.snapshot();
    CHECK(find_issuer(live.issuers, issuer_a.id) != nullptr);
    CHECK(find_issuer(live.issuers, issuer_b.id) != nullptr);
  }

  NvsCredentialStore reloaded;
  CHECK(reloaded.begin());
  const auto persisted = reloaded.snapshot();
  CHECK(find_issuer(persisted.issuers, issuer_a.id) != nullptr);
  CHECK(find_issuer(persisted.issuers, issuer_b.id) != nullptr);
}

void test_concurrent_access() {
  fake_nvs::reset();
  const auto identity = make_identity();
  const auto initial = make_issuer({0x20, 0x00}, 0x10);

  NvsCredentialStore store;
  CHECK(store.begin());
  CHECK(store.provision_identity(identity));
  CHECK(store.addIssuerIfNotExists(initial.id, initial.public_key.data()));
  CHECK(store.save());

  std::atomic<bool> ok{true};
  auto fail = [&] { ok.store(false); };

  std::thread t_add([&] {
    for (int i = 0; i < 60; ++i) {
      const uint8_t slot = static_cast<uint8_t>(i % 8);
      const auto issuer = make_issuer({0x20, slot}, static_cast<uint8_t>(0x20 + slot));
      store.addIssuerIfNotExists(issuer.id, issuer.public_key.data());
      if ((i % 4) == 0 && !store.save()) fail();
    }
    if (!store.save()) fail();
  });
  std::thread t_remove([&] {
    for (int i = 0; i < 60; ++i) {
      const uint8_t slot = static_cast<uint8_t>((i * 3) % 8);
      store.removeIssuerIfExists({0x20, slot});
      if ((i % 5) == 0 && !store.save()) fail();
    }
    if (!store.save()) fail();
  });
  std::thread t_identity([&] {
    for (int i = 0; i < 30; ++i) {
      if ((i % 3) == 0) {
        if (!store.eraseReaderKey()) fail();
      } else if (store.identitySnapshot().private_key.empty()) {
        store.provision_identity(identity);
      }
      if (!store.save()) fail();
    }
  });
  std::thread t_wipe([&] {
    for (int i = 0; i < 12; ++i) {
      if ((i % 4) == 0) {
        if (!store.deleteAllReaderData()) fail();
      } else {
        const auto issuer = make_issuer({0x30, static_cast<uint8_t>(i)}, 0x30);
        store.addIssuerIfNotExists(issuer.id, issuer.public_key.data());
        if (!store.save()) fail();
      }
    }
    if (!store.save()) fail();
  });
  std::thread t_reader([&] {
    for (int i = 0; i < 200; ++i) {
      const auto snap = store.snapshot();
      if (!snap.identity.private_key.empty() &&
          snap.identity.private_key.size() != 32) fail();
      if (!snap.identity.public_key.empty() &&
          snap.identity.public_key.size() != 65) fail();
      if (!snap.identity.group_identifier.empty() &&
          snap.identity.group_identifier.size() != 8) fail();
      for (const auto& issuer : snap.issuers) {
        if (issuer.id.size() != 2 || issuer.public_key.size() != 32) fail();
        for (const auto& endpoint : issuer.endpoints) {
          if (endpoint.id.size() != 2 || endpoint.public_key.size() != 65 ||
              endpoint.public_key_x.size() != 32 ||
              endpoint.persistent_key.size() != 16) {
            fail();
          }
        }
      }
    }
  });

  t_add.join();
  t_remove.join();
  t_identity.join();
  t_wipe.join();
  t_reader.join();
  CHECK(ok.load());

  const auto live = store.snapshot();
  NvsCredentialStore reloaded;
  CHECK(reloaded.begin());
  const auto persisted = reloaded.snapshot();
  CHECK(snapshot_equal(live, persisted));
}

}  // namespace

int main() {
  test_roundtrip_and_erase_key();
  test_erase_key_persists_without_key_material();
  test_failure_paths_leave_ram_and_nvs_consistent();
  test_session_snapshot_commit_and_rollback();
  test_session_removal_preserves_concurrent_issuer_changes();
  test_slow_save_cannot_clobber_newer_state();
  test_concurrent_access();

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
