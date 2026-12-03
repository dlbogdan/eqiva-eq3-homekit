/**
 * @brief The one decision that closes the setup access point.
 *
 * Header-only and free of ESP-IDF types on purpose: this is the decision that ends a
 * person's visit to the setup network, and getting it wrong has twice left someone
 * staring at an error or left the access point up for no reason (bench, 2026-12-03).
 * Keeping it pure means the firmware and the host test
 * (test/host/src/tests.cpp: testSetupFinishGate) run the same code, so a change here
 * shows up as a failing check rather than as another door test.
 */
#pragma once

#include <string_view>

namespace setup_finish {

/// What the request and the board say about themselves at the moment someone asks
/// the setup to finish.
struct Conditions {
  /// The `Host:` header exactly as the browser sent it. It says which address the
  /// browser believes the board lives at, which is the only evidence available that
  /// the page asking really was served by this board.
  std::string_view host;
  /// A Wi-Fi save has been answered successfully since the captive routes were
  /// installed. Nothing else proves the person put their network settings into this
  /// board; the Apple connectivity probe is not evidence of that.
  bool handoffSeen;
  /// The station is associated and holds an address on the home network. Without it
  /// there is no address to hand the person over to, and closing the access point
  /// would leave them with neither.
  bool stationHasAddress;
};

enum class Action {
  Finish,
  Refuse,
};

struct Decision {
  Action action;
  /// For the log: the condition that stopped it, or empty when it is allowed.
  const char *reason;
  /// For the browser: what to say, or empty when it is allowed. Kept short because a
  /// page shows it verbatim.
  const char *message;
};

/// True when `host` is `ip`, or `ip` with a port on the end. Exact, not a prefix:
/// `10.9.30.1` must not pass as `10.9.30.144`.
inline bool hostIs(const std::string_view host, const std::string_view ip) {
  if (host.empty() || ip.empty() || ip == "0.0.0.0") {
    return false;
  }
  if (host == ip) {
    return true;
  }
  return host.size() > ip.size() + 1 && host.compare(0, ip.size(), ip) == 0 &&
         host[ip.size()] == ':';
}

/// Order matters only for the message a person reads: the first failure is the one
/// worth telling them about.
inline Decision decide(const Conditions &c, const std::string_view apIp,
                       const std::string_view lanIp) {
  if (!c.stationHasAddress || lanIp == "0.0.0.0" || lanIp.empty()) {
    return {Action::Refuse, "the station has no address on the home network",
            "The board is not on your network yet"};
  }
  if (!c.handoffSeen) {
    return {Action::Refuse, "no Wi-Fi save was answered in this session",
            "No Wi-Fi settings were saved on the board in this session"};
  }
  // Either of the board's two addresses is acceptable, and deliberately so. While the
  // phone is still associated with the setup access point, only the access point's
  // address is reachable (the board does not forward between its interfaces), so that
  // is where the page asking is normally served from. A phone that has already roamed
  // to the home network reaches the same page over its own Wi-Fi - asked for at the
  // bench on 2026-12-03 by switching networks by hand - and refusing then only closes
  // nothing while confusing the person. What must not be accepted is a page that did
  // not come from this board at all.
  if (!hostIs(c.host, apIp) && !hostIs(c.host, lanIp)) {
    return {Action::Refuse, "the Host header names neither of the board's addresses",
            "The request did not reach the board at its own address"};
  }
  return {Action::Finish, "", ""};
}

}  // namespace setup_finish
