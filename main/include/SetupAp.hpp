#pragma once

/**
 * @brief Close the setup access point once the board is on the home network.
 *
 * Defined in main.cpp. It does not close anything immediately: there is a grace
 * period for the browser that was served by the access point, and the shutdown is
 * re-checked when the grace period ends - if the station connection did not hold,
 * the access point stays, because it is the only way back into the board.
 *
 * Callers are the Wi-Fi callback (a connection established anywhere) and the
 * captive-portal save path (a connection established by the portal itself). The
 * second one matters: an access point that keeps beaconing is what stops a phone
 * from going back to the home network it is meant to be on, and a board that has
 * just joined that network has no further use for it.
 */
void dismiss_setup_ap(void);
