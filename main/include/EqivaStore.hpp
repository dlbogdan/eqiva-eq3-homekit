#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "PairingSlots.hpp"

#include <nvs.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "eqiva/crypto.hpp"
#include "eqiva/session.hpp"
#include "eqiva/types.hpp"

/**
 * @brief NVS-backed registration store for EQIVA locks.
 *
 * Lock credentials are deliberately kept out of the ConfigManager field table
 * and therefore out of the JSON configuration the web portal reads and writes:
 * a user key is a long-lived secret that must not appear in a settings export,
 * a config dump or a portal round-trip. Only redacted views (address, serial,
 * user id, whether a key is present) are exposed to the UI.
 *
 * @note Without flash encryption the NVS pages holding these keys are plain
 * text, like the rest of the configuration. Flash-encrypted installs get an
 * encrypted NVS through the base project's nvs_sec_provider path.
 *
 * Threading: call from the BLE worker task or from boot; the record cache is
 * read by other tasks, so mutations go through a mutex and readers take a copy
 * via the lookup helpers.
 */
class EqivaStore {
public:
  /** One lock's identity plus the credential this device holds for it. */
  struct LockRecord {
    static constexpr uint32_t kMagic = 0x45515631U;  // "EQV1"
    static constexpr uint32_t kVersion = 1U;
    enum Flag : uint8_t {
      HasAddress = 1U << 0,
      HasUserKey = 1U << 1,
      /**
       * Written before PAIRING_REQUEST is sent, cleared when the lock has
       * accepted the credential. A record left pending after a reboot means the
       * lock may already hold a slot we have to prove we can use.
       */
      Pending = 1U << 2,
    };

    uint32_t magic = kMagic;
    uint32_t version = kVersion;
    std::array<uint8_t, 6> address{};
    eqiva::AesKey userKey{};
    std::array<char, 16> serial{};   // "NEQ..." as printed on the Key Card
    std::array<char, 24> name{};     // user name this device asks the lock to store
    uint8_t userId = 255;
    uint8_t flags = 0;
    uint16_t reserved = 0;

    bool valid() const {
      return magic == kMagic && version == kVersion;
    }
    /**
     * @brief Make the record unusable, keeping the key material from lingering.
     *
     * A plain `LockRecord{}` does not invalidate anything: the default member
     * initialisers write the magic and version back, and valid() tests only
     * those two fields. Every removal therefore has to call this, or the slot
     * still reads as a stored lock after discard(), remove() and compaction.
     */
    LockRecord &clear() {
      magic = 0;
      version = 0;
      address.fill(0);
      userKey.fill(0);
      serial.fill(0);
      name.fill(0);
      userId = 255;
      flags = 0;
      reserved = 0;
      return *this;
    }
    bool hasAddress() const {
      return (flags & HasAddress) != 0U;
    }
    bool hasUserKey() const {
      return (flags & HasUserKey) != 0U;
    }
    bool pending() const {
      return (flags & Pending) != 0U;
    }
    std::string serialString() const;
    std::string nameString() const;
    eqiva::Credentials credentials() const;
  };

  /** Behavioural settings, separate from credentials so either can change alone. */
  struct Settings {
    static constexpr uint32_t kVersion = 1U;
    uint32_t version = kVersion;
    /** Period between unsolicited status reads; 0 means command-only. */
    uint16_t pollIntervalSec = 300;
    /**
     * Whether a target-state change coming from the lock layer itself may move
     * the bolt. Off by default, and it must stay off unless an owner asks.
     *
     * The inherited LockManager is full of auto-lock by another name: it starts
     * with targetState=LOCKED and publishes a hardware action carrying that from
     * begin() at every boot, its momentary-unlock timer re-locks after a
     * timeout, and an NFC tap with lockAlwaysLock sets LOCKED. Our subscriber
     * used to turn any of those into a reconcile, which commands the bolt
     * whenever a fresh read disagrees. The board restarts on a flash, on opening
     * the serial console and on a watchdog, so that behaviour locked an unlocked
     * door about twenty seconds after every reset - indistinguishable from the
     * lock's own auto-lock feature. Measured on 2026-12-02: a boot reconcile read
     * `unlocked` and the following session in the same job ran the motor for
     * 7.6 s and reported `locked`.
     * With this off those paths only read and publish what the lock says. An
     * explicit lock/unlock arriving over /eqiva/action is unaffected, and so is a
      * target state that came from a person: the Home app, an NFC tag, MQTT. The
      * gate is on the board deciding for itself, not on requests.
     *
     * This byte used to be reserved and was zero, so records written by the
     * previous firmware load it as off; kVersion stays 1 so pollIntervalSec
     * survives the upgrade.
     */
    uint8_t autoActuation = 0;
    /**
     * Keep the BLE link open between jobs instead of closing it at the end of
     * each session. Off by default. It makes repeated reads/commands much faster
     * (~0.2 s instead of 1-5 s on the measured lock), but it has two hard costs
     * the UI warns about before enabling it:
     *  - the lock's radio stays connected continuously, draining its batteries;
     *  - the lock accepts only one BLE central at a time, so while this board
     *    holds the link the vendor phone app (and any other controller) cannot
     *    connect to control the door.
     *
     * This byte used to be reserved and was zero, so records written by the
     * previous firmware load it as off; kVersion stays 1 so pollIntervalSec and
     * autoActuation survive the upgrade.
     */
    uint8_t persistentLink = 0;
  };
  static_assert(sizeof(Settings) == 8, "NVS Settings layout must stay stable across firmware upgrades");

  static constexpr size_t kMaxLocks = 4;

  EqivaStore() = default;
  EqivaStore(const EqivaStore &) = delete;
  EqivaStore &operator=(const EqivaStore &) = delete;

  /** Loads records and settings. Safe to call once at boot. */
  bool begin();

  /** Copies of records, so a reader never holds a pointer across a mutation. */
  size_t lockCount() const;
  bool lock(size_t index, LockRecord &out) const;
  bool findByAddress(const std::array<uint8_t, 6> &address, LockRecord &out) const;
  /** The record used when only one lock is configured. */
  bool primary(LockRecord &out) const;

  /**
   * @brief Reserve a slot for a pairing that has not happened yet.
   *
   * Never overwrites a credential the lock has already accepted: the candidate
   * goes beside it and the older one is dropped by commit(), not here.
   *
   * The candidate key is stored before the request goes out: if power is lost
   * after the lock committed the slot, the reboot still knows which key to try
   * instead of burning another slot.
   */
  bool stagePending(const LockRecord &record, size_t &indexOut);

  /** Mark a staged pairing as accepted, with the user id the lock assigned. */
  bool commit(size_t index, const eqiva::Credentials &credentials, const std::string &name);

  /** Drop a staged pairing that the lock rejected. */
  bool discard(size_t index);

  /** Forget a lock completely, including its credential. */
  bool remove(size_t index);

  Settings settings() const;
  bool saveSettings(const Settings &settings);

private:
  static const char *TAG;
  static constexpr const char *kNamespace = "eqiva_locks";

  // One fixed-size NVS blob is the whole commit unit: ESP-IDF NVS writes each
  // nvs_set_blob() immediately (nvs_commit() is a no-op for the normal handle),
  // so the old per-slot writes could not be rolled back after a mid-sequence
  // failure. The single blob is ~316 bytes and replaces cnt + r0..r3.
  struct StoreState {
    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t count = 0;
    LockRecord records[kMaxLocks]{};
  };

  bool openIfNeeded();
  bool loadLocked();
  bool loadLegacyLocked();
  bool persistLocked(StoreState &state);
  static void resetState(StoreState &state);
  static void compactState(StoreState &state);
  static void normalizeState(StoreState &state);
  // Slot state in the shape the pairing-slot policy reasons about (PairingSlots.hpp);
  // taken under m_mutex, so the decision and the write see the same store.
  static std::array<eqiva::store::SlotFacts, kMaxLocks> slotFacts(const StoreState &state);

  mutable SemaphoreHandle_t m_mutex = nullptr;
  nvs_handle_t m_handle = 0;
  bool m_opened = false;
  StoreState m_state{};
  Settings m_settings{};
};
