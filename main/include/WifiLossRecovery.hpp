/**
 * @brief The two decisions behind recovering from a lost uplink on its own.
 *
 * Header-only and free of ESP-IDF types on purpose, exactly like
 * `main/include/SetupFinish.hpp`: these are the decisions that put a lock's own
 * access point on the air without anyone asking, and the decision that takes it
 * back down again. Both have left a person standing at a door with no way in, on
 * this family of boards, so a change here has to answer to a check
 * (`test/host/src/tests.cpp: testWifiLossRecovery`) and not to a door run.
 *
 * The behaviour contract is the one HomeKey-ESP32 carries in `b5711da` (the
 * feature) and `1bf83a5` (making the portal findable), ported through
 * `patch-recover-from-wifi-loss.md`. Its §2 rules are carried over verbatim except
 * where a rule is marked here: this fork deleted every clock that closes the setup
 * access point on 2026-12-03 (four of them, `main.cpp`), because each one closed a
 * live setup network under someone who was still working. So the idle timer below
 * only ever applies to a portal the watchdog raised itself, never to one a person
 * or a credential-free boot asked for.
 */
#pragma once

#include <cstdint>

namespace wifi_loss {

/// What one tick of the main loop knows about the uplink.
struct Watch {
  /// `misc_config_t::apOnWifiLossEnabled`: the master switch, per board.
  bool featureEnabled;
  /// The uplink on this board is Ethernet, and the Wi-Fi station is not carrying
  /// anything. Falling into a Wi-Fi portal there would take a working board down.
  bool ethernetUplink;
  /// Continuous station downtime tolerated before the portal appears. 0 disables
  /// the fallback, which is what `AP_ON_WIFI_LOSS_GRACE_S 0` means.
  uint32_t graceMs;
  /// A setup access point is up in this boot, whoever asked for it.
  bool portalUp;
  /// Its bring-up is scheduled and has not finished.
  bool portalStartInProgress;
  /// When the station last stopped having an address; 0 while it has one.
  uint32_t staDownSinceMs;
  uint32_t nowMs;
};

enum class Action {
  None,
  RaisePortal,
};

struct Decision {
  Action action;
  /// For the log: why nothing happened, empty when it is time.
  const char *reason;
};

/**
 * @brief Whether the setup access point should come up because the uplink is gone.
 *
 * Downtime, never a count of disconnect events: HomeSpan retries the station on its
 * own backoff and every attempt drops it, so a counter that is not reset by a
 * successful connection eventually trips on blips that have already recovered.
 * Downtime is therefore measured from the last address the board was handed.
 */
inline Decision decide(const Watch &w) {
  if (!w.featureEnabled) {
    return {Action::None, "disabled in configuration"};
  }
  if (w.ethernetUplink) {
    return {Action::None, "this board's uplink is Ethernet"};
  }
  if (w.graceMs == 0) {
    return {Action::None, "the grace period is 0"};
  }
  if (w.portalUp || w.portalStartInProgress) {
    return {Action::None, "a setup access point is already up in this boot"};
  }
  if (w.staDownSinceMs == 0) {
    return {Action::None, "the station has an address"};
  }
  // Unsigned wrap makes this correct across a millis() rollover, which at 2^32 ms
  // is 49.7 days: inside the life of a board mounted at a door.
  if (w.nowMs - w.staDownSinceMs < w.graceMs) {
    return {Action::None, ""};
  }
  return {Action::RaisePortal, ""};
}

/// How long the station has been down, or 0 when it is up.
inline uint32_t downtimeMs(const uint32_t staDownSinceMs, const uint32_t nowMs) {
  return staDownSinceMs == 0 ? 0 : nowMs - staDownSinceMs;
}

/// What one tick knows about a portal that is up.
struct PortalWatch {
  /// Idle time allowed before rebooting to retry the stored credentials. 0 holds
  /// the portal open forever, which is what a bench run sits on deliberately.
  uint32_t timeoutMs;
  /// This portal was raised by the watchdog, not asked for by a person. Deliberate
  /// deviation from the porting guide: in this fork **only** a watchdog-raised
  /// portal is ever closed by a clock. An onboarding portal is closed by the
  /// browser's `POST /setup/finish` and by nothing else (`main.cpp`, 2026-12-03:
  /// four timeouts closed a live setup network under someone working, twice on one
  /// day), and a person who pressed **Start AP** in the UI must not be cut off by a
  /// timer they never set.
  bool raisedByWatchdog;
  /// When this portal became reachable.
  uint32_t upSinceMs;
  uint32_t nowMs;
  /// Silence since the last HTTP request the web server served.
  uint32_t requestIdleMs;
  /// Something is associated with the access point right now.
  bool clientAssociated;
  /// A save task is still running: its config would be written and never applied.
  bool saveInProgress;
  /// An OTA is running. Rebooting inside one of the whole-partition uploads leaves
  /// a board with no application, which on a sealed board is a service call.
  bool otaInProgress;
  /// A GPIO lock output is mid-transition, so its automatic revert would be lost.
  bool lockOutputActive;
  /// The EQIVA worker has a bolt in motion. Nothing survives the reboot to follow
  /// it up, and the person at the door is watching the bolt, not the log. `main.cpp`
  /// reads this lazily: the first pass over this decision passes **false**, meaning
  /// "not consulted", and a `Reboot` from that pass is a candidate whose expensive
  /// facts (this one, and `storedCredentials`) are then re-read and put through this
  /// same function. A `Reboot` is only ever acted on from the second pass.
  bool boltInMotion;
  /// There are stored credentials worth retrying. Without them a reboot buys
  /// nothing and the board cycles forever. Pass **true** to mean "not consulted".
  bool storedCredentials;
};

enum class Exit {
  Hold,
  Reboot,
};

struct ExitDecision {
  Exit exit;
  /// For the log: what is holding the reboot off, empty when it is time.
  const char *reason;
};

/**
 * @brief Whether the watchdog-raised portal may now reboot the board.
 *
 * The timer is an idle timer, not a deadline: every request the web server serves
 * re-arms it, and the window doubles while a client is associated, because a phone
 * that auto-joined for its captive-portal probe produces no traffic of its own
 * while someone typing a changed passphrase does.
 */
inline ExitDecision decideExit(const PortalWatch &p) {
  if (!p.raisedByWatchdog) {
    return {Exit::Hold, "the access point was asked for, and a clock does not close it"};
  }
  if (p.timeoutMs == 0) {
    return {Exit::Hold, "the portal timeout is 0, which holds it open"};
  }
  if (p.saveInProgress) {
    return {Exit::Hold, "a settings save is still running"};
  }
  if (p.otaInProgress) {
    return {Exit::Hold, "an update is being written to flash"};
  }
  if (p.lockOutputActive || p.boltInMotion) {
    return {Exit::Hold, "a lock output is still moving"};
  }
  if (p.nowMs - p.upSinceMs < p.timeoutMs) {
    return {Exit::Hold, ""};
  }
  const uint32_t neededIdle = p.clientAssociated ? p.timeoutMs * 2 : p.timeoutMs;
  if (p.requestIdleMs < neededIdle) {
    return {Exit::Hold, "the portal has web activity in it"};
  }
  if (!p.storedCredentials) {
    return {Exit::Hold, "there are no stored credentials to retry"};
  }
  return {Exit::Reboot, ""};
}

}  // namespace wifi_loss
