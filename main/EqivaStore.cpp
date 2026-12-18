#include "EqivaStore.hpp"
#include "PairingSlots.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

#include "esp_log.h"

#include "eqiva/key_card.hpp"

const char *EqivaStore::TAG = "EqivaStore";

namespace {

constexpr const char *kCountKey = "cnt";
constexpr const char *kSettingsKey = "set";

std::string fixedToString(const char *chars, size_t capacity) {
  size_t len = 0;
  while (len < capacity && chars[len] != '\0') {
    ++len;
  }
  return std::string(chars, len);
}

void copyFixed(char *dest, size_t capacity, const std::string &value) {
  std::memset(dest, 0, capacity);
  const size_t len = std::min(value.size(), capacity - 1);
  std::memcpy(dest, value.data(), len);
}

std::string slotKey(size_t index) {
  return std::string("r") + std::to_string(index);
}

}  // namespace

std::string EqivaStore::LockRecord::serialString() const {
  return fixedToString(serial.data(), serial.size());
}

std::string EqivaStore::LockRecord::nameString() const {
  return fixedToString(name.data(), name.size());
}

eqiva::Credentials EqivaStore::LockRecord::credentials() const {
  eqiva::Credentials credentials;
  credentials.userId = userId;
  credentials.userKey = userKey;
  credentials.hasUserKey = hasUserKey();
  return credentials;
}

bool EqivaStore::begin() {
  if (m_mutex == nullptr) {
    m_mutex = xSemaphoreCreateMutex();
    if (m_mutex == nullptr) {
      ESP_LOGE(TAG, "Failed to create store mutex");
      return false;
    }
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  const bool ok = loadLocked();
  xSemaphoreGive(m_mutex);
  return ok;
}

bool EqivaStore::openIfNeeded() {
  if (m_opened) {
    return true;
  }
  const esp_err_t err = nvs_open(kNamespace, NVS_READWRITE, &m_handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "nvs_open(%s) failed: %s", kNamespace, esp_err_to_name(err));
    return false;
  }
  m_opened = true;
  return true;
}

bool EqivaStore::loadLocked() {
  if (!openIfNeeded()) {
    return false;
  }

  m_count = 0;
  m_records.fill(LockRecord{}.clear());

  uint8_t storedCount = 0;
  if (nvs_get_u8(m_handle, kCountKey, &storedCount) == ESP_OK) {
    m_count = std::min<size_t>(storedCount, kMaxLocks);
  }

  size_t usable = 0;
  for (size_t index = 0; index < m_count; ++index) {
    LockRecord record{};
    size_t len = sizeof(LockRecord);
    const esp_err_t err = nvs_get_blob(m_handle, slotKey(index).c_str(), &record, &len);
    if (err == ESP_OK && len == sizeof(LockRecord) && record.valid()) {
      m_records[index] = record;
      usable = index + 1;
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
      ESP_LOGW(TAG, "Slot %u is unreadable (%s); ignoring it", static_cast<unsigned>(index), esp_err_to_name(err));
    }
  }
  // A slot that was counted but never written, or written by a newer firmware,
  // must not leave a gap that later lookups read as a lock.
  m_count = usable;

  Settings settings{};
  size_t settingsLen = sizeof(Settings);
  const esp_err_t settingsErr = nvs_get_blob(m_handle, kSettingsKey, &settings, &settingsLen);
  if (settingsErr == ESP_OK && settingsLen == sizeof(Settings) && settings.version == Settings::kVersion) {
    m_settings = settings;
  }

  for (size_t index = 0; index < m_count; ++index) {
    const LockRecord &record = m_records[index];
    ESP_LOGI(TAG, "Lock %u: %s user=%u %s%s", static_cast<unsigned>(index),
             record.hasAddress() ? eqiva::formatAddress(record.address).c_str() : "no address",
             record.userId, record.hasUserKey() ? "credential stored" : "no credential",
             record.pending() ? " (unconfirmed)" : "");
  }
  return true;
}

void EqivaStore::abortTransactionLocked() {
  // Drop the handle's uncommitted working state and reopen lazily on the next
  // mutation. Closing without nvs_commit() leaves the last committed layout on
  // flash, matching the RAM snapshot restored by the caller.
  if (m_opened) {
    nvs_close(m_handle);
    m_handle = 0;
    m_opened = false;
  }
}

bool EqivaStore::stageCountLocked() {
  const esp_err_t err = nvs_set_u8(m_handle, kCountKey, static_cast<uint8_t>(m_count));
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to store lock count: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

bool EqivaStore::stageRecordLocked(size_t index) {
  const esp_err_t err = nvs_set_blob(m_handle, slotKey(index).c_str(), &m_records[index], sizeof(LockRecord));
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to store lock %u: %s", static_cast<unsigned>(index), esp_err_to_name(err));
    return false;
  }
  return true;
}

bool EqivaStore::commitLocked() {
  const esp_err_t err = nvs_commit(m_handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to commit lock store: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

bool EqivaStore::compactLocked() {
  const size_t originalCount = m_count;
  std::vector<size_t> movedDestinations;
  size_t kept = 0;
  for (size_t index = 0; index < originalCount; ++index) {
    if (!m_records[index].valid()) {
      continue;
    }
    if (kept != index) {
      m_records[kept] = m_records[index];
      m_records[index] = LockRecord{}.clear();
      movedDestinations.push_back(kept);
    }
    ++kept;
  }

  // Write every replacement slot before erasing any old slot. The whole
  // sequence is still uncommitted, so a failure here can be discarded by
  // closing the handle and the last committed layout stays intact.
  for (size_t destination : movedDestinations) {
    if (!stageRecordLocked(destination)) {
      return false;
    }
  }
  for (size_t index = kept; index < originalCount; ++index) {
    const esp_err_t err = nvs_erase_key(m_handle, slotKey(index).c_str());
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
      ESP_LOGE(TAG, "Failed to erase lock slot %u: %s", static_cast<unsigned>(index), esp_err_to_name(err));
      return false;
    }
  }
  m_count = kept;
  return true;
}

size_t EqivaStore::lockCount() const {
  if (m_mutex == nullptr) {
    return 0;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  const size_t count = m_count;
  xSemaphoreGive(m_mutex);
  return count;
}

bool EqivaStore::lock(size_t index, LockRecord &out) const {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  const bool found = index < m_count && m_records[index].valid();
  if (found) {
    out = m_records[index];
  }
  xSemaphoreGive(m_mutex);
  return found;
}

bool EqivaStore::findByAddress(const std::array<uint8_t, 6> &address, LockRecord &out) const {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  bool found = false;
  for (size_t index = 0; index < m_count; ++index) {
    if (m_records[index].valid() && m_records[index].hasAddress() && m_records[index].address == address) {
      out = m_records[index];
      found = true;
      break;
    }
  }
  xSemaphoreGive(m_mutex);
  return found;
}

bool EqivaStore::primary(LockRecord &out) const {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  // Prefer a confirmed credential over a pending one: a half-completed pairing
  // must not take over the lock that already works.
  bool found = false;
  for (int pass = 0; pass < 2 && !found; ++pass) {
    for (size_t index = 0; index < m_count; ++index) {
      const LockRecord &record = m_records[index];
      if (!record.valid() || !record.hasUserKey()) {
        continue;
      }
      const bool wanted = (pass == 0) ? !record.pending() : record.pending();
      if (wanted) {
        out = record;
        found = true;
        break;
      }
    }
  }
  xSemaphoreGive(m_mutex);
  return found;
}

std::vector<eqiva::store::SlotFacts> EqivaStore::slotFactsLocked() const {
  std::vector<eqiva::store::SlotFacts> facts;
  facts.reserve(m_count);
  for (size_t index = 0; index < m_count; ++index) {
    const LockRecord &record = m_records[index];
    facts.push_back(eqiva::store::SlotFacts{record.valid(), record.hasAddress(), record.address, record.pending()});
  }
  return facts;
}

bool EqivaStore::stagePending(const LockRecord &record, size_t &indexOut) {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  bool stored = false;
  const auto previousRecords = m_records;
  const size_t previousCount = m_count;
  do {
    if (!openIfNeeded()) {
      break;
    }
    if (!record.hasAddress() || !record.hasUserKey()) {
      ESP_LOGE(TAG, "Refusing to stage an incomplete pairing record");
      break;
    }
    // Where the candidate goes, and what is deliberately left alone: a credential the
    // lock already accepted is never the staging slot, because a re-registration that
    // fails before it reaches the lock discards what it staged - overwriting the
    // working record there meant the board was left with neither key (PairingSlots.hpp).
    // A pending record for the same address is still reused, so a repeated Key Card for
    // a pairing that never confirmed costs no second user id.
    size_t slot = kMaxLocks;
    const auto decision = eqiva::store::pickStageSlot(slotFactsLocked(), kMaxLocks, record.address, slot);
    if (decision == eqiva::store::StageSlot::NoFreeSlot) {
      ESP_LOGW(TAG, "No free slot: %zu locks already stored, and none of them is a candidate to overwrite",
               kMaxLocks);
      break;
    }
    if (decision == eqiva::store::StageSlot::ReusePending) {
      ESP_LOGI(TAG, "Re-staging the pairing already pending for %s in slot %u",
               eqiva::formatAddress(record.address).c_str(), static_cast<unsigned>(slot));
    }

    LockRecord staged = record;
    staged.magic = LockRecord::kMagic;
    staged.version = LockRecord::kVersion;
    staged.flags |= LockRecord::HasAddress | LockRecord::HasUserKey | LockRecord::Pending;
    staged.reserved = 0;
    m_records[slot] = staged;
    const bool countChanged = slot >= m_count;
    if (countChanged) {
      m_count = slot + 1;
    }
    if (!stageRecordLocked(slot) || (countChanged && !stageCountLocked()) || !commitLocked()) {
      m_records = previousRecords;
      m_count = previousCount;
      abortTransactionLocked();
      break;
    }
    indexOut = slot;
    stored = true;
    ESP_LOGI(TAG, "Staged pairing for %s as slot %u, awaiting lock confirmation",
             eqiva::formatAddress(staged.address).c_str(), static_cast<unsigned>(slot));
  } while (false);
  xSemaphoreGive(m_mutex);
  return stored;
}

bool EqivaStore::commit(size_t index, const eqiva::Credentials &credentials, const std::string &name) {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  bool stored = false;
  const auto previousRecords = m_records;
  const size_t previousCount = m_count;
  do {
    if (index >= m_count || !m_records[index].valid() || !openIfNeeded()) {
      ESP_LOGE(TAG, "Cannot commit unknown slot %u", static_cast<unsigned>(index));
      break;
    }
    const std::array<uint8_t, 6> address = m_records[index].address;
    const auto superseded = eqiva::store::supersededOnCommit(slotFactsLocked(), index, address);

    LockRecord &record = m_records[index];
    record.userKey = credentials.userKey;
    // The lock chooses the slot; whatever it answered is the identity we use.
    record.userId = credentials.userId;
    record.flags |= LockRecord::HasUserKey;
    if (!name.empty()) {
      copyFixed(record.name.data(), record.name.size(), name);
    }
    record.flags &= ~static_cast<uint8_t>(LockRecord::Pending);

    if (!stageRecordLocked(index)) {
      m_records = previousRecords;
      m_count = previousCount;
      abortTransactionLocked();
      break;
    }

    // Only now is the credential it replaced dropped, in the same uncommitted
    // transaction: until the commit succeeds, the old working credential stays
    // on flash and is restored in RAM on any failure.
    if (!superseded.empty()) {
      for (size_t other : superseded) {
        ESP_LOGW(TAG, "Forgetting the credential slot %u that %s just replaced", static_cast<unsigned>(other),
                 eqiva::formatAddress(address).c_str());
        m_records[other] = LockRecord{}.clear();
      }
      if (!compactLocked() || !stageCountLocked()) {
        m_records = previousRecords;
        m_count = previousCount;
        abortTransactionLocked();
        break;
      }
    }

    if (!commitLocked()) {
      m_records = previousRecords;
      m_count = previousCount;
      abortTransactionLocked();
      break;
    }
    stored = true;
    ESP_LOGI(TAG, "Lock %u registered: user id %u, credential confirmed", static_cast<unsigned>(index),
             credentials.userId);
  } while (false);
  xSemaphoreGive(m_mutex);
  return stored;
}

bool EqivaStore::discard(size_t index) {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  bool removed = false;
  const auto previousRecords = m_records;
  const size_t previousCount = m_count;
  do {
    if (index >= m_count || !openIfNeeded()) {
      break;
    }
    m_records[index] = LockRecord{}.clear();
    if (!compactLocked() || !stageCountLocked() || !commitLocked()) {
      m_records = previousRecords;
      m_count = previousCount;
      abortTransactionLocked();
      break;
    }
    removed = true;
    ESP_LOGW(TAG, "Dropped unconfirmed pairing record %u", static_cast<unsigned>(index));
  } while (false);
  xSemaphoreGive(m_mutex);
  return removed;
}

bool EqivaStore::remove(size_t index) {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  bool removed = false;
  const auto previousRecords = m_records;
  const size_t previousCount = m_count;
  do {
    if (index >= m_count || !openIfNeeded()) {
      break;
    }
    m_records[index] = LockRecord{}.clear();
    if (!compactLocked() || !stageCountLocked() || !commitLocked()) {
      m_records = previousRecords;
      m_count = previousCount;
      abortTransactionLocked();
      break;
    }
    removed = true;
    ESP_LOGW(TAG, "Forgetting lock %u including its credential", static_cast<unsigned>(index));
  } while (false);
  xSemaphoreGive(m_mutex);
  return removed;
}

EqivaStore::Settings EqivaStore::settings() const {
  if (m_mutex == nullptr) {
    return Settings{};
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  const Settings copy = m_settings;
  xSemaphoreGive(m_mutex);
  return copy;
}

bool EqivaStore::saveSettings(const Settings &settings) {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  bool stored = false;
  do {
    if (!openIfNeeded()) {
      break;
    }
    Settings copy = settings;
    copy.version = Settings::kVersion;
    if (nvs_set_blob(m_handle, kSettingsKey, &copy, sizeof(Settings)) != ESP_OK) {
      abortTransactionLocked();
      break;
    }
    if (!commitLocked()) {
      abortTransactionLocked();
      break;
    }
    m_settings = copy;
    stored = true;
  } while (false);
  xSemaphoreGive(m_mutex);
  return stored;
}
