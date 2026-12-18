// Host TLV8 + fake-NVS tests for AccessCodeManager (M5/M9):
// response status codes for validation and persistence failures, NVS round
// trips and simulated reboots, and purge consistency on erase/commit failure.

#include "AccessCodeManager.hpp"
#include "nvs.h"

#include <cstdio>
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

constexpr uint8_t kOpTag = 0x01;
constexpr uint8_t kRequestTag = 0x02;
constexpr uint8_t kResponseTag = 0x03;
constexpr uint8_t kIdTag = 0x01;
constexpr uint8_t kCodeTag = 0x02;
constexpr uint8_t kStatusTag = 0x04;

constexpr uint8_t kOpList = 0x01;
constexpr uint8_t kOpRead = 0x02;
constexpr uint8_t kOpAdd = 0x03;
constexpr uint8_t kOpUpdate = 0x04;
constexpr uint8_t kOpRemove = 0x05;

TLV8 add_request(const std::string& code) {
  TLV8 fragment;
  fragment.add(kCodeTag, code.size(), reinterpret_cast<const uint8_t*>(code.data()));
  TLV8 req;
  req.add(kOpTag, static_cast<uint64_t>(kOpAdd));
  req.add(kRequestTag, fragment);
  return req;
}

TLV8 update_request(uint16_t id, const std::string& code) {
  TLV8 fragment;
  fragment.add(kIdTag, sizeof(id), reinterpret_cast<const uint8_t*>(&id));
  fragment.add(kCodeTag, code.size(), reinterpret_cast<const uint8_t*>(code.data()));
  TLV8 req;
  req.add(kOpTag, static_cast<uint64_t>(kOpUpdate));
  req.add(kRequestTag, fragment);
  return req;
}

TLV8 remove_request(uint16_t id) {
  TLV8 fragment;
  fragment.add(kIdTag, sizeof(id), reinterpret_cast<const uint8_t*>(&id));
  TLV8 req;
  req.add(kOpTag, static_cast<uint64_t>(kOpRemove));
  req.add(kRequestTag, fragment);
  return req;
}

TLV8 read_request(uint16_t id) {
  TLV8 fragment;
  fragment.add(kIdTag, sizeof(id), reinterpret_cast<const uint8_t*>(&id));
  TLV8 req;
  req.add(kOpTag, static_cast<uint64_t>(kOpRead));
  req.add(kRequestTag, fragment);
  return req;
}

TLV8 list_request() {
  TLV8 req;
  req.add(kOpTag, static_cast<uint64_t>(kOpList));
  return req;
}

struct ResponseFragment {
  uint16_t id = 0;
  std::string code;
  bool has_code = false;
  uint8_t status = 0xFF;
};

struct ParsedResponse {
  uint8_t operation = 0xFF;
  std::vector<ResponseFragment> fragments;
};

ParsedResponse parse_response(const std::vector<uint8_t>& bytes) {
  ParsedResponse parsed;
  if (bytes.empty()) return parsed;
  std::vector<uint8_t> mutable_bytes = bytes;
  TLV8 root;
  root.unpack(mutable_bytes.data(), mutable_bytes.size());
  auto op = root.find(kOpTag);
  if (op != root.end()) {
    parsed.operation = op->getVal<uint8_t>();
  }
  for (auto it = root.begin(); it != root.end(); ++it) {
    if (it->getTag() != kResponseTag) continue;
    TLV8 sub;
    sub.unpack(it);
    // HomeSpan's TLV8::add merges adjacent control-response values into one
    // stream; split them back into fragments at each identifier tag.
    ResponseFragment current;
    bool have_current = false;
    for (auto sit = sub.begin(); sit != sub.end(); ++sit) {
      if (sit->getTag() == kIdTag) {
        if (have_current) parsed.fragments.push_back(current);
        current = ResponseFragment{};
        current.id = sit->getVal<uint16_t>();
        have_current = true;
      } else if (sit->getTag() == kCodeTag && have_current) {
        current.has_code = true;
        current.code.assign(reinterpret_cast<const char*>(sit->get()), sit->getLen());
      } else if (sit->getTag() == kStatusTag && have_current) {
        current.status = sit->getVal<uint8_t>();
      }
    }
    if (have_current) parsed.fragments.push_back(current);
  }
  return parsed;
}

ParsedResponse send(AccessCodeManager& manager, TLV8& request) {
  return parse_response(manager.handle_write(request));
}

void testAddUpdateReadListAndReload() {
  fake_nvs::reset();
  AccessCodeManager manager;
  manager.init();

  TLV8 req = add_request("1234");
  ParsedResponse r = send(manager, req);
  CHECK(r.operation == kOpAdd);
  CHECK(r.fragments.size() == 1);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Success);
  CHECK(r.fragments.size() == 1 && r.fragments[0].id == 1);
  CHECK(r.fragments.size() == 1 && r.fragments[0].has_code && r.fragments[0].code == "1234");
  CHECK(manager.validateCode("1234"));

  req = add_request("5678");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Success);
  CHECK(r.fragments.size() == 1 && r.fragments[0].id == 2);

  // Update validation: duplicate other, non-digit, short, long, missing.
  req = update_request(2, "1234");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Duplicate);
  req = update_request(2, "12a4");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::InvalidChar);
  req = update_request(2, "123");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::TooShort);
  req = update_request(2, "12345678901234567");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::TooLong);
  req = update_request(99, "2468");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::DoesNotExist);
  CHECK(manager.validateCode("5678"));
  CHECK(!manager.validateCode("24a4"));

  // Updating to its own code is allowed; updating to a new valid code works.
  req = update_request(2, "5678");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Success);
  req = update_request(2, "9999");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Success);
  CHECK(r.fragments.size() == 1 && r.fragments[0].code == "9999");
  CHECK(manager.validateCode("9999"));
  CHECK(!manager.validateCode("5678"));

  // Read + list responses.
  req = read_request(2);
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Success);
  CHECK(r.fragments.size() == 1 && r.fragments[0].code == "9999");
  req = read_request(99);
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::DoesNotExist);

  req = list_request();
  r = send(manager, req);
  CHECK(r.fragments.size() == 2);
  CHECK(r.fragments.size() == 2 && r.fragments[0].id == 1 && r.fragments[0].code == "1234");
  CHECK(r.fragments.size() == 2 && r.fragments[1].id == 2 && r.fragments[1].code == "9999");

  // Simulated reboot: new manager loads both codes and their updates.
  AccessCodeManager reloaded;
  reloaded.init();
  CHECK(reloaded.validateCode("1234"));
  CHECK(reloaded.validateCode("9999"));
  CHECK(!reloaded.validateCode("5678"));

  // Remove: missing id reports DoesNotExist, existing id removes and persists.
  req = remove_request(99);
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::DoesNotExist);
  req = remove_request(2);
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Success);
  CHECK(manager.validateCode("1234"));
  CHECK(!manager.validateCode("9999"));

  AccessCodeManager after_remove;
  after_remove.init();
  CHECK(after_remove.validateCode("1234"));
  CHECK(!after_remove.validateCode("9999"));
}

void testMaxCodes() {
  fake_nvs::reset();
  AccessCodeManager manager(4, 16, 2);
  manager.init();
  TLV8 req = add_request("1111");
  CHECK(send(manager, req).fragments.size() == 1);
  req = add_request("2222");
  CHECK(send(manager, req).fragments[0].status == AccessCodeStatus::Success);
  req = add_request("3333");
  ParsedResponse r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::ExceededMax);
  CHECK(manager.validateCode("1111"));
  CHECK(!manager.validateCode("3333"));
}

void testPersistenceFailuresReturnUnknownAndLeaveState() {
  fake_nvs::reset();
  AccessCodeManager manager;
  manager.init();
  TLV8 req = add_request("1234");
  CHECK(send(manager, req).fragments[0].status == AccessCodeStatus::Success);

  // Add: set_blob fails -> Unknown, code absent from RAM and reload.
  fake_nvs::fail_next_set();
  req = add_request("5678");
  ParsedResponse r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Unknown);
  CHECK(!manager.validateCode("5678"));
  {
    AccessCodeManager reloaded;
    reloaded.init();
    CHECK(reloaded.validateCode("1234"));
    CHECK(!reloaded.validateCode("5678"));
  }

  // Add: commit fails -> Unknown too.
  fake_nvs::fail_next_commit();
  req = add_request("5678");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Unknown);
  CHECK(!manager.validateCode("5678"));

  // Update: persistence failure -> Unknown and old code still works.
  fake_nvs::fail_next_commit();
  req = update_request(1, "4321");
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Unknown);
  CHECK(manager.validateCode("1234"));
  CHECK(!manager.validateCode("4321"));

  // Remove: persistence failure -> Unknown and code still present.
  fake_nvs::fail_next_set();
  req = remove_request(1);
  r = send(manager, req);
  CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Unknown);
  CHECK(manager.validateCode("1234"));
  {
    AccessCodeManager reloaded;
    reloaded.init();
    CHECK(reloaded.validateCode("1234"));
  }
}

void testPurgeFailuresAndStaticErase() {
  fake_nvs::reset();
  AccessCodeManager manager;
  manager.init();
  TLV8 req = add_request("1234");
  CHECK(send(manager, req).fragments[0].status == AccessCodeStatus::Success);

  // Erase failure: purge false, RAM and persisted blob still agree on the code.
  fake_nvs::fail_next_erase();
  CHECK(!manager.purge_codes());
  CHECK(manager.validateCode("1234"));
  {
    AccessCodeManager reloaded;
    reloaded.init();
    CHECK(reloaded.validateCode("1234"));
  }

  // Commit failure after erase: fake NVS keeps committed blob; same invariant.
  fake_nvs::fail_next_commit();
  CHECK(!manager.purge_codes());
  CHECK(manager.validateCode("1234"));
  {
    AccessCodeManager reloaded;
    reloaded.init();
    CHECK(reloaded.validateCode("1234"));
  }

  // Successful purge: RAM empty and reload sees no codes.
  CHECK(manager.purge_codes());
  CHECK(!manager.validateCode("1234"));
  {
    AccessCodeManager reloaded;
    reloaded.init();
    CHECK(!reloaded.validateCode("1234"));
  }

  // Static erase works without a live manager (keypad disabled unpair path).
  req = add_request("2468");
  CHECK(send(manager, req).fragments[0].status == AccessCodeStatus::Success);
  CHECK(manager.validateCode("2468"));
  CHECK(AccessCodeManager::erasePersistedCodes());
  CHECK(AccessCodeManager::erasePersistedCodes());  // idempotent when key is absent
  {
    AccessCodeManager reloaded;
    reloaded.init();
    CHECK(!reloaded.validateCode("2468"));
  }
}

void testCorruptStoredBlobIsHandledSafely() {
  const auto writeStoredBlob = [](const std::vector<uint8_t>& blob) {
    nvs_handle handle;
    CHECK(nvs_open("acc_codes", NVS_READWRITE, &handle) == ESP_OK);
    CHECK(nvs_set_blob(handle, "access_codes", blob.data(), blob.size()) == ESP_OK);
    CHECK(nvs_commit(handle) == ESP_OK);
    nvs_close(handle);
  };

  // Top-level is not an array: unpack/format failure, fresh table.
  fake_nvs::reset();
  writeStoredBlob({0xC1, 0xC1});
  {
    AccessCodeManager manager;
    manager.init();
    CHECK(!manager.validateCode("1234"));
    TLV8 req = add_request("1234");
    ParsedResponse r = send(manager, req);
    CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Success);
    CHECK(manager.validateCode("1234"));
  }

  // Array with a wrong-union entry: skipped safely, valid entries (if any)
  // load and a new code can still be added.
  fake_nvs::reset();
  writeStoredBlob({0x91, 0x01});  // [1]
  {
    AccessCodeManager manager;
    manager.init();
    CHECK(!manager.validateCode("1234"));
    TLV8 req = add_request("2468");
    ParsedResponse r = send(manager, req);
    CHECK(r.fragments.size() == 1 && r.fragments[0].status == AccessCodeStatus::Success);
    CHECK(manager.validateCode("2468"));
  }
}

}  // namespace

int main() {
  testAddUpdateReadListAndReload();
  testMaxCodes();
  testPersistenceFailuresReturnUnknownAndLeaveState();
  testPurgeFailuresAndStaticErase();
  testCorruptStoredBlobIsHandledSafely();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
