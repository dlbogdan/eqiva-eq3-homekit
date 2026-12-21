#include "EqivaStore.hpp"
#include "PairingSlots.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

#include "esp_log.h"

#include "eqiva/key_card.hpp"

const char *EqivaStore::TAG = "EqivaStore";

namespace {

// One blob is the whole lock store. ESP-IDF's normal NVS handle writes every
// nvs_set_blob()/nvs_erase_key() immediately and nvs_commit() is a no-op, so a
// multi-key update cannot be rolled back on failure. A single fixed-size blob
// keeps the commit point to one NVS key; the old cnt/r0..r3 layout is still
// readable once for upgrades.
constexpr const char *kStoreKey = "locks";
constexpr const char *kLegacyCountKey = "cnt";
constexpr const char *kSettingsKey = "set";
constexpr uint32_t kStoreMagic = 0x45515332U;  // "EQS2"
constexpr uint32_t kStoreVersion = 1U;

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

void legacySlotKey(size_t index, char out[4]) {
  out[0] = 'r';
  out[1] = static_cast<char>('0' + index);
  out[2] = '\0';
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

void EqivaStore::resetState(StoreState &state) {
  state.magic = kStoreMagic;
  state.version = kStoreVersion;
  state.count = 0;
  for (auto &record : state.records) {
    record.clear();
  }
}

void EqivaStore::compactState(StoreState &state) {
  const size_t originalCount = std::min<size_t>(state.count, kMaxLocks);
  size_t kept = 0;
  for (size_t index = 0; index < originalCount; ++index) {
    if (!state.records[index].valid()) {
      state.records[index].clear();
      continue;
    }
    if (kept != index) {
      state.records[kept] = state.records[index];
      state.records[index].clear();
    }
    ++kept;
  }
  for (size_t index = kept; index < kMaxLocks; ++index) {
    state.records[index].clear();
  }
  state.count = static_cast<uint32_t>(kept);
}

void EqivaStore::normalizeState(StoreState &state) {
  state.magic = kStoreMagic;
  state.version = kStoreVersion;
  if (state.count > kMaxLocks) {
    state.count = kMaxLocks;
  }
  for (size_t index = state.count; index < kMaxLocks; ++index) {
    state.records[index].clear();
  }
}

bool EqivaStore::persistLocked(StoreState &state) {
  normalizeState(state);
  // nvs_set_blob() replaces the single key atomically from the reader's point
  // of view: the old blob stays live if the write fails. Do not touch RAM
  // state until this returns true.
  const esp_err_t err = nvs_set_blob(m_handle, kStoreKey, &state, sizeof(StoreState));
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to store lock record blob: %s", esp_err_to_name(err));
    return false;
  }
  const esp_err_t commit_err = nvs_commit(m_handle);
  if (commit_err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to commit lock record blob: %s", esp_err_to_name(commit_err));
    return false;
  }
  return true;
}

bool EqivaStore::loadLegacyLocked() {
  resetState(m_state);

  uint8_t storedCount = 0;
  if (nvs_get_u8(m_handle, kLegacyCountKey, &storedCount) == ESP_OK) {
    m_state.count = static_cast<uint32_t>(std::min<size_t>(storedCount, kMaxLocks));
  }
  for (size_t index = 0; index < m_state.count; ++index) {
    LockRecord record{};
    size_t len = sizeof(LockRecord);
    char key[4];
    legacySlotKey(index, key);
    const esp_err_t err = nvs_get_blob(m_handle, key, &record, &len);
    if (err == ESP_OK && len == sizeof(LockRecord) && record.valid()) {
      m_state.records[index] = record;
    } else {
      m_state.records[index].clear();
      if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "Legacy slot %u is unreadable (%s); ignoring it",
                 static_cast<unsigned>(index), esp_err_to_name(err));
      }
    }
  }
  compactState(m_state);
  if (m_state.count > 0) {
    // Persist the migrated single-blob layout now. If this fails the old keys
    // remain intact and the next boot retries the migration.
    if (persistLocked(m_state)) {
      ESP_LOGI(TAG, "Migrated %u lock record(s) to the single-blob store",
               static_cast<unsigned>(m_state.count));
    } else {
      ESP_LOGW(TAG, "Legacy lock records loaded but migration will retry on the next save");
    }
  }
  return true;
}

bool EqivaStore::loadLocked() {
  if (!openIfNeeded()) {
    return false;
  }

  resetState(m_state);

  bool loaded = false;
  size_t blobSize = 0;
  const esp_err_t sizeErr = nvs_get_blob(m_handle, kStoreKey, nullptr, &blobSize);
  if (sizeErr == ESP_OK) {
    if (blobSize == sizeof(StoreState)) {
      StoreState loadedState{};
      size_t len = sizeof(loadedState);
      const esp_err_t err = nvs_get_blob(m_handle, kStoreKey, &loadedState, &len);
      if (err == ESP_OK && len == sizeof(loadedState) &&
          loadedState.magic == kStoreMagic && loadedState.version == kStoreVersion &&
          loadedState.count <= kMaxLocks) {
        m_state = loadedState;
        compactState(m_state);
        loaded = true;
      } else {
        ESP_LOGE(TAG, "Stored lock blob is invalid (err=%s len=%u magic=0x%08lx count=%lu); starting empty",
                 esp_err_to_name(err), static_cast<unsigned>(len),
                 static_cast<unsigned long>(loadedState.magic),
                 static_cast<unsigned long>(loadedState.count));
      }
    } else {
      ESP_LOGE(TAG, "Stored lock blob has unexpected size %u (expected %u); starting empty",
               static_cast<unsigned>(blobSize), static_cast<unsigned>(sizeof(StoreState)));
    }
  } else if (sizeErr == ESP_ERR_NVS_NOT_FOUND) {
    // Upgrade path only: the new key never existed. Once the new key exists a
    // corrupt value must not resurrect stale legacy slots.
    if (!loadLegacyLocked()) {
      return false;
    }
    loaded = true;
  } else {
    ESP_LOGE(TAG, "Error (%s) getting lock blob size; starting empty", esp_err_to_name(sizeErr));
  }
  if (!loaded) {
    resetState(m_state);
  }

  Settings settings{};
  size_t settingsLen = sizeof(Settings);
  const esp_err_t settingsErr = nvs_get_blob(m_handle, kSettingsKey, &settings, &settingsLen);
  if (settingsErr == ESP_OK && settingsLen == sizeof(Settings) && settings.version == Settings::kVersion) {
    m_settings = settings;
  }

  for (size_t index = 0; index < m_state.count; ++index) {
    const LockRecord &record = m_state.records[index];
    (void)record;
    ESP_LOGI(TAG, "Lock %u: %s user=%u %s%s", static_cast<unsigned>(index),
             record.hasAddress() ? eqiva::formatAddress(record.address).c_str() : "no address",
             record.userId, record.hasUserKey() ? "credential stored" : "no credential",
             record.pending() ? " (unconfirmed)" : "");
  }
  return true;
}

size_t EqivaStore::lockCount() const {
  if (m_mutex == nullptr) {
    return 0;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  const size_t count = m_state.count;
  xSemaphoreGive(m_mutex);
  return count;
}

bool EqivaStore::lock(size_t index, LockRecord &out) const {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  const bool found = index < m_state.count && m_state.records[index].valid();
  if (found) {
    out = m_state.records[index];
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
  for (size_t index = 0; index < m_state.count; ++index) {
    if (m_state.records[index].valid() && m_state.records[index].hasAddress() &&
        m_state.records[index].address == address) {
      out = m_state.records[index];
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
    for (size_t index = 0; index < m_state.count; ++index) {
      const LockRecord &record = m_state.records[index];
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

std::array<eqiva::store::SlotFacts, EqivaStore::kMaxLocks> EqivaStore::slotFacts(const StoreState &state) {
  std::array<eqiva::store::SlotFacts, kMaxLocks> facts{};
  for (size_t index = 0; index < kMaxLocks; ++index) {
    if (index >= state.count) {
      continue;
    }
    const LockRecord &record = state.records[index];
    facts[index] = eqiva::store::SlotFacts{record.valid(), record.hasAddress(), record.address,
                                           record.pending()};
  }
  return facts;
}

bool EqivaStore::stagePending(const LockRecord &record, size_t &indexOut) {
  if (m_mutex == nullptr) {
    return false;
  }
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  bool stored = false;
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
    StoreState candidate = m_state;
    size_t slot = kMaxLocks;
    const auto facts = slotFacts(candidate);
    const auto decision = eqiva::store::pickStageSlot(facts, kMaxLocks, record.address, slot);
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
    candidate.records[slot] = staged;
    if (slot >= candidate.count) {
      candidate.count = static_cast<uint32_t>(slot + 1);
    }
    if (!persistLocked(candidate)) {
      break;
    }
    m_state = candidate;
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
  do {
    if (index >= m_state.count || !m_state.records[index].valid() || !openIfNeeded()) {
      ESP_LOGE(TAG, "Cannot commit unknown slot %u", static_cast<unsigned>(index));
      break;
    }
    StoreState candidate = m_state;
    const std::array<uint8_t, 6> address = candidate.records[index].address;
    const auto superseded = eqiva::store::supersededOnCommit(slotFacts(candidate), index, address);

    LockRecord &record = candidate.records[index];
    record.userKey = credentials.userKey;
    // The lock chooses the slot; whatever it answered is the identity we use.
    record.userId = credentials.userId;
    record.flags |= LockRecord::HasUserKey;
    if (!name.empty()) {
      copyFixed(record.name.data(), record.name.size(), name);
    }
    record.flags &= ~static_cast<uint8_t>(LockRecord::Pending);

    // The credential it replaced is dropped in the same single-blob write:
    // until the write succeeds, the old working record remains in RAM and NVS.
    if (!superseded.empty()) {
      for (size_t other : superseded) {
        ESP_LOGW(TAG, "Forgetting the credential slot %u that %s just replaced", static_cast<unsigned>(other),
                 eqiva::formatAddress(address).c_str());
        candidate.records[other].clear();
      }
    }
    compactState(candidate);
    if (!persistLocked(candidate)) {
      break;
    }
    m_state = candidate;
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
  do {
    if (index >= m_state.count || !openIfNeeded()) {
      break;
    }
    StoreState candidate = m_state;
    candidate.records[index].clear();
    compactState(candidate);
    if (!persistLocked(candidate)) {
      break;
    }
    m_state = candidate;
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
  do {
    if (index >= m_state.count || !openIfNeeded()) {
      break;
    }
    StoreState candidate = m_state;
    candidate.records[index].clear();
    compactState(candidate);
    if (!persistLocked(candidate)) {
      break;
    }
    m_state = candidate;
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
      break;
    }
    const esp_err_t commitErr = nvs_commit(m_handle);
    if (commitErr != ESP_OK) {
      ESP_LOGE(TAG, "Failed to commit settings blob: %s", esp_err_to_name(commitErr));
      break;
    }
    m_settings = copy;
    stored = true;
  } while (false);
  xSemaphoreGive(m_mutex);
  return stored;
}
