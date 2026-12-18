#pragma once

// Copy-on-read holder for the MQTT status fields shared between the esp-mqtt
// task, the event loop and the HTTP/WebSocket tasks.
//
// The connection flag is a single atomic. The error code/message pair is
// guarded by one mutex so a reader never sees one without the other, and the
// last-state-payload cache has its own mutex because publishing is serialized
// by the callback helpers below (the callback runs while the state lock is
// held, so do not call back into this object from it). Every accessor returns
// a value or a copy, never a reference into the storage.
//
// Header-only and free of ESP types so the locking pattern is stress-tested on
// the host (test/host/src/mqtt_status_state_test.cpp).

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

class MqttStatusState {
public:
  struct Snapshot {
    bool connected = false;
    uint8_t errorCode = 0;
    std::string errorMessage;
  };

  void setConnected(bool connected) {
    connected_.store(connected, std::memory_order_release);
  }

  bool connected() const {
    return connected_.load(std::memory_order_acquire);
  }

  void setError(uint8_t code, std::string_view message) {
    std::lock_guard<std::mutex> lock(statusMutex_);
    errorCode_ = code;
    errorMessage_ = std::string(message);
  }

  uint8_t errorCode() const {
    std::lock_guard<std::mutex> lock(statusMutex_);
    return errorCode_;
  }

  std::string errorMessage() const {
    std::lock_guard<std::mutex> lock(statusMutex_);
    return errorMessage_;
  }

  Snapshot snapshot() const {
    Snapshot out;
    out.connected = connected();
    std::lock_guard<std::mutex> lock(statusMutex_);
    out.errorCode = errorCode_;
    out.errorMessage = errorMessage_;
    return out;
  }

  /**
   * @brief Update the cached state payload and publish it if it changed.
   *
   * The compare, cache update and callback are serialized under the state
   * mutex so two tasks cannot publish an older payload after a newer one.
   * Returns true when the callback ran.
   */
  template <typename PublishFn>
  bool publishStateIfChanged(std::string_view payload, PublishFn &&publish) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (lastStatePayload_ == payload) {
      return false;
    }
    lastStatePayload_ = std::string(payload);
    publish(lastStatePayload_);
    return true;
  }

  /** Publish unconditionally (a reconnecting broker holds nothing) and reset the cache. */
  template <typename PublishFn>
  void publishStateUnconditional(std::string_view payload, PublishFn &&publish) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    lastStatePayload_ = std::string(payload);
    publish(lastStatePayload_);
  }

  std::string statePayload() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return lastStatePayload_;
  }

private:
  std::atomic<bool> connected_{false};

  mutable std::mutex statusMutex_;
  uint8_t errorCode_ = 0;
  std::string errorMessage_;

  mutable std::mutex stateMutex_;
  std::string lastStatePayload_;
};
