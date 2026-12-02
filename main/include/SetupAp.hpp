#pragma once

/**
 * @brief How long the setup access point waits for the lock to be registered.
 *
 * The access point is the address the phone's browser is working from: the board
 * does not forward between its access point interface and its station interface
 * (`CONFIG_LWIP_IP_FORWARD is not set`), so while that browser is open, 192.168.4.1
 * is the only thing it can talk to. Closing the access point when the board joins
 * the home network therefore closes the door on the pairing that is about to
 * happen. It stays up until the lock is registered - `close_setup_ap_now()` - or
 * until this long has passed, whichever comes first, so that walking away from a
 * half-finished onboarding does not leave an open access point behind.
 */
inline constexpr int SETUP_AP_HOLD_UNTIL_PAIRED_MS = 300000;

/**
 * @brief Start closing the setup access point after `holdMs`.
 *
 * Defined in main.cpp. It does not close anything immediately: there is a grace
 * period for the browser that was served by the access point, and the shutdown is
 * re-checked when that period ends - if the station connection did not hold, the
 * access point stays, because it is the only way back into the board.
 *
 * Callers are the Wi-Fi callback (a connection established anywhere, which wants a
 * short grace period) and the captive-portal save path (a connection established by
 * the portal itself, which wants the hold above: the person still has a lock to
 * register). An access point that keeps beaconing is what stops a phone from going
 * back to the home network it is meant to be on, so this always ends one way or
 * another.
 */
void dismiss_setup_ap(int holdMs);

/**
 * @brief Cut the waiting period short and close the setup access point now.
 *
 * Only acts if a shutdown is already being held; otherwise there is nothing
 * scheduled and this does nothing at all, which is what makes it safe to call from
 * the lock-status endpoint on the LAN too. `reason` goes into the log, because the
 * question "why did the access point disappear" is asked from the phone, and the
 * answer is only ever here.
 *
 * @return true if a shutdown was pending and has now been requested, false if there
 *         was nothing to hurry along. Callers that expect something to happen as a
 *         result - the handoff page, which wants the phone to move to the
 *         home-network address - use that to decide whether to wait for it.
 */
bool close_setup_ap_now(const char *reason);

/**
 * @brief How long to wait, after the handoff page is served, for the phone to reach
 * the board on its home-network address.
 *
 * The phone has to leave the setup access point, associate with the home network and
 * then make the request the countdown page issues. Measured on 2026-12-02 the whole
 * sequence landed about 7-10 s after the page was served, so this is that with
 * generous room.
 */
inline constexpr int HANDOFF_ARRIVAL_WAIT_MS = 20000;

/**
 * @brief Note that a handoff has just been handed to the browser.
 *
 * Called when the handoff page has been sent, which is as close to "the person is
 * looking at it" as HTTP gets: the board cannot see the page render. If nothing then
 * arrives at the home-network address within HANDOFF_ARRIVAL_WAIT_MS, main.cpp raises
 * the setup access point again, because a phone sitting on a page it cannot load has
 * no way back otherwise.
 */
void handoff_expected();

/**
 * @brief Note that a request reached the board over its station interface.
 *
 * Clears the wait above. Called from the web server for any request whose `Host`
 * header is the board's home-network address, which cannot be reached from the setup
 * access point at all (no forwarding between the two interfaces), so such a request
 * is proof the phone made the move.
 */
void handoff_arrived();
