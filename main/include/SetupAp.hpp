#pragma once

/**
 * @brief End the setup access point and restart the board.
 *
 * Defined in main.cpp. This is the setup access point's only ending condition, and it
 * is an event rather than a clock: the access point stays up until the board has
 * nothing left to do over it, and then the board restarts as an ordinary station with
 * the full route table, HomeKit and MQTT running.
 *
 * Three events ask for it: a lock registration completes over the access point, a
 * network save lands on a board that already has a lock, or the ending page (/go) is
 * served. `reason` is what lands in the log, because "why did that network disappear"
 * is asked from the phone and only ever answered here.
 *
 * Timers were tried here first and all four failed a real run: a 12 s association
 * grace, then 45 s when 12 s measured too short, then a 300 s cap on an abandoned
 * setup, then an extension driven by activity on the lock endpoints. The last flash
 * carrying the 45 s grace closed the access point under a pairing page in progress,
 * twice, on 2026-12-03.
 */
void end_setup_ap(const char *reason);
