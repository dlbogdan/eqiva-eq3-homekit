#pragma once

// Pure access-code table and validation policy for the HomeKit Access Code
// service and the keypad. Kept free of ESP-IDF, NVS, msgpack and TLV8 types so
// it can be checked on the host (test/host/src/access_code_table_test.cpp and
// access_code_concurrency_test.cpp).
//
// Persistence is delegated to caller-provided callbacks. Every mutation builds
// a candidate snapshot, persists it with no state lock held (so keypad
// validation is never blocked on flash/NVS), and only swaps it into memory
// when persistence succeeds. Readers therefore never see a torn entry or a
// mutation that failed to persist.

#include <algorithm>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

/** HAP Access Code Control Point status codes. */
namespace AccessCodeStatus {
constexpr uint8_t Success = 0x00;
constexpr uint8_t Unknown = 0x01;
constexpr uint8_t ExceededMax = 0x02;
constexpr uint8_t Duplicate = 0x04;
constexpr uint8_t TooShort = 0x05;
constexpr uint8_t TooLong = 0x06;
constexpr uint8_t InvalidChar = 0x07;
constexpr uint8_t InvalidRequest = 0x08;
constexpr uint8_t DoesNotExist = 0x09;
}  // namespace AccessCodeStatus

/** One stored access code. */
struct AccessCode {
  uint16_t id = 0;
  std::string code;
  uint8_t flags = 0;
  uint8_t status = 0;
};

class AccessCodeTable {
public:
  using PersistFn = std::function<bool(const std::vector<AccessCode> &)>;
  using EraseFn = std::function<bool()>;

  AccessCodeTable(uint8_t min_length, uint8_t max_length, uint8_t max_codes,
                  PersistFn persist = {}, EraseFn erase = {})
      : min_code_length(min_length),
        max_code_length(max_length),
        max_access_codes(max_codes),
        persist_(std::move(persist)),
        erase_(std::move(erase)) {}

  uint8_t minLength() const { return min_code_length; }
  uint8_t maxLength() const { return max_code_length; }
  uint8_t maxCodes() const { return max_access_codes; }

  /** Replace the loaded table (used by AccessCodeManager::init). */
  void load(std::vector<AccessCode> codes) {
    std::lock_guard op(op_mutex_);
    uint16_t max_id = 0;
    for (const auto &entry : codes) {
      if (entry.id > max_id) max_id = entry.id;
    }
    State next;
    next.codes = std::move(codes);
    next.next_id = static_cast<uint16_t>(max_id + 1U);
    std::lock_guard lock(state_mutex_);
    state_ = std::move(next);
  }

  std::vector<AccessCode> list() const {
    std::lock_guard lock(state_mutex_);
    return state_.codes;
  }

  bool read(uint16_t id, AccessCode &out) const {
    std::lock_guard lock(state_mutex_);
    for (const auto &entry : state_.codes) {
      if (entry.id == id) {
        out = entry;
        return true;
      }
    }
    return false;
  }

  bool validateCode(const std::string &code) const {
    std::lock_guard lock(state_mutex_);
    for (const auto &entry : state_.codes) {
      if (entry.code == code) {
        return true;
      }
    }
    return false;
  }

  size_t size() const {
    std::lock_guard lock(state_mutex_);
    return state_.codes.size();
  }

  /**
   * @brief Validate length, digits and duplicates.
   * @param ignoreId Entry to ignore for the duplicate check (update self-match).
   */
  uint8_t validate_constraints(const std::string &code, uint16_t ignoreId = 0) const {
    std::lock_guard lock(state_mutex_);
    return validateConstraintsLocked(state_.codes, code, ignoreId);
  }

  /** Add a code, persist and commit. Returns the HAP status code. */
  uint8_t add(const std::string &code, AccessCode &result) {
    std::lock_guard op(op_mutex_);
    State snapshot = takeState();
    uint8_t status = validateConstraintsLocked(snapshot.codes, code, 0);
    if (status == AccessCodeStatus::Success && snapshot.codes.size() >= max_access_codes) {
      status = AccessCodeStatus::ExceededMax;
    }
    if (status != AccessCodeStatus::Success) {
      result = AccessCode{};
      result.code = code;
      result.status = status;
      return status;
    }

    AccessCode created;
    created.id = nextAvailableId(snapshot.codes, snapshot.next_id);
    created.code = code;
    created.flags = 0;
    created.status = AccessCodeStatus::Success;

    std::vector<AccessCode> candidate = snapshot.codes;
    candidate.push_back(created);
    const uint16_t next_id = static_cast<uint16_t>(created.id + 1U);
    if (!persist(candidate)) {
      result = AccessCode{};
      result.code = code;
      result.status = AccessCodeStatus::Unknown;
      return AccessCodeStatus::Unknown;
    }
    commit(State{std::move(candidate), next_id});
    result = created;
    return AccessCodeStatus::Success;
  }

  /** Update a code, validate including duplicates (excluding self), persist and commit. */
  uint8_t update(uint16_t id, const std::string &code, AccessCode &result) {
    std::lock_guard op(op_mutex_);
    State snapshot = takeState();
    const auto it = findById(snapshot.codes, id);
    if (it == snapshot.codes.end()) {
      result = AccessCode{};
      result.id = id;
      result.code = code;
      result.status = AccessCodeStatus::DoesNotExist;
      return AccessCodeStatus::DoesNotExist;
    }
    const uint8_t status = validateConstraintsLocked(snapshot.codes, code, id);
    if (status != AccessCodeStatus::Success) {
      result = AccessCode{};
      result.id = id;
      result.code = code;
      result.status = status;
      return status;
    }

    std::vector<AccessCode> candidate = snapshot.codes;
    const size_t index = static_cast<size_t>(it - snapshot.codes.begin());
    candidate[index].code = code;
    candidate[index].status = AccessCodeStatus::Success;
    if (!persist(candidate)) {
      result = AccessCode{};
      result.id = id;
      result.code = code;
      result.status = AccessCodeStatus::Unknown;
      return AccessCodeStatus::Unknown;
    }
    const AccessCode updated = candidate[index];
    commit(State{std::move(candidate), snapshot.next_id});
    result = updated;
    return AccessCodeStatus::Success;
  }

  /** Remove a code, persist and commit. */
  uint8_t remove(uint16_t id, AccessCode &result) {
    std::lock_guard op(op_mutex_);
    State snapshot = takeState();
    const auto it = findById(snapshot.codes, id);
    if (it == snapshot.codes.end()) {
      result = AccessCode{};
      result.id = id;
      result.status = AccessCodeStatus::DoesNotExist;
      return AccessCodeStatus::DoesNotExist;
    }
    AccessCode removed = *it;
    removed.status = AccessCodeStatus::Success;

    std::vector<AccessCode> candidate = snapshot.codes;
    candidate.erase(candidate.begin() + (it - snapshot.codes.begin()));
    if (!persist(candidate)) {
      result = AccessCode{};
      result.id = id;
      result.status = AccessCodeStatus::Unknown;
      return AccessCodeStatus::Unknown;
    }
    commit(State{std::move(candidate), snapshot.next_id});
    result = removed;
    return AccessCodeStatus::Success;
  }

  /**
   * @brief Erase persisted codes first, then clear memory.
   *
   * On erase failure the table is left untouched so RAM and NVS keep agreeing
   * on the old code list instead of becoming divergent until reboot.
   */
  bool purge() {
    std::lock_guard op(op_mutex_);
    bool erased = true;
    if (erase_) {
      erased = erase_();
    } else if (persist_) {
      erased = persist_({});
    }
    if (!erased) {
      return false;
    }
    commit(State{});
    return true;
  }

private:
  struct State {
    std::vector<AccessCode> codes;
    uint16_t next_id = 1;
  };

  State takeState() const {
    std::lock_guard lock(state_mutex_);
    return state_;
  }

  void commit(State next) {
    std::lock_guard lock(state_mutex_);
    state_ = std::move(next);
  }

  bool persist(const std::vector<AccessCode> &candidate) const {
    return !persist_ || persist_(candidate);
  }

  static std::vector<AccessCode>::const_iterator findById(const std::vector<AccessCode> &codes, uint16_t id) {
    return std::find_if(codes.begin(), codes.end(), [id](const AccessCode &entry) { return entry.id == id; });
  }

  static uint16_t nextAvailableId(const std::vector<AccessCode> &codes, uint16_t candidate) {
    uint16_t id = candidate == 0 ? 1 : candidate;
    for (;;) {
      const bool used = std::any_of(codes.begin(), codes.end(), [id](const AccessCode &entry) { return entry.id == id; });
      if (!used) return id;
      ++id;
      if (id == 0) id = 1;
    }
  }

  uint8_t validateConstraintsLocked(const std::vector<AccessCode> &codes, const std::string &code,
                                    uint16_t ignoreId) const {
    if (code.size() < min_code_length) return AccessCodeStatus::TooShort;
    if (code.size() > max_code_length) return AccessCodeStatus::TooLong;
    if (!std::all_of(code.begin(), code.end(), [](char c) { return c >= '0' && c <= '9'; })) {
      return AccessCodeStatus::InvalidChar;
    }
    for (const auto &existing : codes) {
      if (ignoreId != 0 && existing.id == ignoreId) continue;
      if (existing.code == code) return AccessCodeStatus::Duplicate;
    }
    return AccessCodeStatus::Success;
  }

  const uint8_t min_code_length;
  const uint8_t max_code_length;
  const uint8_t max_access_codes;
  const PersistFn persist_;
  const EraseFn erase_;
  mutable std::mutex op_mutex_;
  mutable std::mutex state_mutex_;
  State state_;
};
