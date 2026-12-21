#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "esp_err.h"

typedef uint32_t nvs_handle_t;
typedef nvs_handle_t nvs_handle;

typedef enum {
  NVS_READONLY = 0,
  NVS_READWRITE = 1,
} nvs_open_mode_t;

namespace fake_nvs {

struct Backend {
  std::mutex mutex;
  // namespace -> key -> blob. ESP-IDF's normal NVS handle writes every
  // nvs_set_blob()/nvs_erase_key() immediately; nvs_commit() is a no-op and
  // nvs_close() does not roll back. Model that here (no staged working copy),
  // so failure-path tests exercise real persistence semantics.
  std::map<std::string, std::map<std::string, std::vector<uint8_t>>> committed;
  struct HandleState {
    std::string ns;
  };
  std::map<nvs_handle_t, HandleState> handles;
  nvs_handle_t next_handle = 1;

  int fail_sets = 0;
  int fail_erases = 0;
  std::vector<int> fail_set_at;
  std::vector<int> fail_erase_at;
  int delay_next_set_ms = 0;
  int set_calls = 0;
  int erase_calls = 0;

  std::atomic<bool> set_in_progress{false};
};

inline Backend& backend() {
  static Backend instance;
  return instance;
}

inline void reset() {
  Backend& b = backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  b.committed.clear();
  b.handles.clear();
  b.next_handle = 1;
  b.fail_sets = 0;
  b.fail_erases = 0;
  b.fail_set_at.clear();
  b.fail_erase_at.clear();
  b.delay_next_set_ms = 0;
  b.set_calls = 0;
  b.erase_calls = 0;
  b.set_in_progress.store(false);
}

inline void fail_next_set() {
  Backend& b = backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  ++b.fail_sets;
}

inline void fail_next_erase() {
  Backend& b = backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  ++b.fail_erases;
}

inline void delay_next_set_ms(int ms) {
  Backend& b = backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  b.delay_next_set_ms = ms;
}

inline void fail_set_call(int call) {
  Backend& b = backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  b.fail_set_at.push_back(call);
}

inline void fail_erase_call(int call) {
  Backend& b = backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  b.fail_erase_at.push_back(call);
}

inline void reset_counters() {
  Backend& b = backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  b.fail_sets = 0;
  b.fail_erases = 0;
  b.fail_set_at.clear();
  b.fail_erase_at.clear();
  b.delay_next_set_ms = 0;
  b.set_calls = 0;
  b.erase_calls = 0;
  b.set_in_progress.store(false);
}

}  // namespace fake_nvs

inline esp_err_t nvs_open(const char* namespace_name, nvs_open_mode_t,
                          nvs_handle_t* out_handle) {
  if (!namespace_name || !out_handle) return ESP_ERR_INVALID_ARG;
  auto& b = fake_nvs::backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  const nvs_handle_t handle = b.next_handle++;
  b.handles[handle] = fake_nvs::Backend::HandleState{namespace_name};
  *out_handle = handle;
  return ESP_OK;
}

inline void nvs_close(nvs_handle_t handle) {
  auto& b = fake_nvs::backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  b.handles.erase(handle);
}

inline esp_err_t nvs_set_blob(nvs_handle_t handle, const char* key,
                              const void* value, size_t length) {
  int delay = 0;
  {
    auto& b = fake_nvs::backend();
    std::lock_guard<std::mutex> lock(b.mutex);
    delay = b.delay_next_set_ms;
    b.delay_next_set_ms = 0;
  }
  if (delay > 0) {
    fake_nvs::backend().set_in_progress.store(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(delay));
    fake_nvs::backend().set_in_progress.store(false);
  }

  auto& b = fake_nvs::backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  const int set_call = ++b.set_calls;
  if (b.fail_sets > 0) {
    --b.fail_sets;
    return ESP_FAIL;
  }
  if (std::find(b.fail_set_at.begin(), b.fail_set_at.end(), set_call) != b.fail_set_at.end()) {
    return ESP_FAIL;
  }
  auto handle_it = b.handles.find(handle);
  if (handle_it == b.handles.end()) return ESP_ERR_NVS_INVALID_HANDLE;
  const std::string& ns = handle_it->second.ns;
  if (!value && length != 0) return ESP_ERR_INVALID_ARG;
  if (length == 0) {
    b.committed[ns][key].clear();
  } else {
    b.committed[ns][key] = std::vector<uint8_t>(
        static_cast<const uint8_t*>(value),
        static_cast<const uint8_t*>(value) + length);
  }
  return ESP_OK;
}

inline esp_err_t nvs_erase_key(nvs_handle_t handle, const char* key) {
  auto& b = fake_nvs::backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  const int erase_call = ++b.erase_calls;
  if (b.fail_erases > 0) {
    --b.fail_erases;
    return ESP_FAIL;
  }
  if (std::find(b.fail_erase_at.begin(), b.fail_erase_at.end(), erase_call) != b.fail_erase_at.end()) {
    return ESP_FAIL;
  }
  auto handle_it = b.handles.find(handle);
  if (handle_it == b.handles.end()) return ESP_ERR_NVS_INVALID_HANDLE;
  auto ns_it = b.committed.find(handle_it->second.ns);
  if (ns_it == b.committed.end()) return ESP_ERR_NVS_NOT_FOUND;
  auto key_it = ns_it->second.find(key);
  if (key_it == ns_it->second.end()) return ESP_ERR_NVS_NOT_FOUND;
  ns_it->second.erase(key_it);
  return ESP_OK;
}

inline esp_err_t nvs_commit(nvs_handle_t handle) {
  auto& b = fake_nvs::backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  auto handle_it = b.handles.find(handle);
  if (handle_it == b.handles.end()) return ESP_ERR_NVS_INVALID_HANDLE;
  // No-op in ESP-IDF's normal NVS handle; writes are already durable.
  return ESP_OK;
}

inline esp_err_t nvs_get_blob(nvs_handle_t handle, const char* key,
                              void* out_value, size_t* length) {
  auto& b = fake_nvs::backend();
  std::lock_guard<std::mutex> lock(b.mutex);
  auto handle_it = b.handles.find(handle);
  if (handle_it == b.handles.end()) return ESP_ERR_NVS_INVALID_HANDLE;
  const auto& state = handle_it->second;
  const auto ns_it = b.committed.find(state.ns);
  if (ns_it == b.committed.end()) return ESP_ERR_NVS_NOT_FOUND;
  const auto key_it = ns_it->second.find(key);
  if (key_it == ns_it->second.end()) return ESP_ERR_NVS_NOT_FOUND;
  const auto& stored = key_it->second;
  if (!length) return ESP_ERR_INVALID_ARG;
  if (!out_value) {
    *length = stored.size();
    return ESP_OK;
  }
  if (*length < stored.size()) return ESP_ERR_NVS_INVALID_LENGTH;
  std::memcpy(out_value, stored.data(), stored.size());
  *length = stored.size();
  return ESP_OK;
}


inline esp_err_t nvs_set_u8(nvs_handle_t handle, const char* key, uint8_t value) {
  return nvs_set_blob(handle, key, &value, sizeof(value));
}

inline esp_err_t nvs_get_u8(nvs_handle_t handle, const char* key, uint8_t* out_value) {
  size_t length = sizeof(*out_value);
  const esp_err_t err = nvs_get_blob(handle, key, out_value, &length);
  if (err != ESP_OK) return err;
  return length == sizeof(*out_value) ? ESP_OK : ESP_ERR_NVS_INVALID_LENGTH;
}
