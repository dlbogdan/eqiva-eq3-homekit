#pragma once

/**
 * @brief End onboarding: close the setup access point and restart the board.
 *
 * Defined in main.cpp. This is the setup access point's only ending condition, and it
 * is an event rather than a clock: the access point is up until a lock registration
 * completes over it, and then the board restarts so it comes back as an ordinary
 * station with the full route table and HomeKit running.
 *
 * Called from the lock status endpoint when a status report shows a credential on the
 * board and this session reached that endpoint over the setup access point - the
 * session part matters, because a board that is simply already registered is not
 * evidence that anyone finished anything.
 *
 * Timers were tried here first and all four failed a real run: a 12 s association
 * grace, then 45 s when 12 s measured too short, then a 300 s cap on an abandoned
 * setup, then an extension driven by activity on the lock endpoints. The last flash
 * carrying the 45 s grace closed the access point under a pairing page in progress,
 * twice, on 2026-12-03.
 */
void finish_setup_ap_after_registration();
