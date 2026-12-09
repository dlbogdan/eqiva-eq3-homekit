#pragma once

/**
 * @brief Close the setup access point and restart the board: onboarding is over.
 *
 * Defined in main.cpp. Two callers: the explicit `POST /setup/finish`, sent by the page
 * that already holds the board's home-network address (`WebServerManager.cpp`), and the
 * portal watchdog, which is the one clock allowed to close a portal in this fork - and
 * only a portal it raised itself (`main.cpp`, `portal_watchdog_tick`). The access
 * point's own address stops answering shortly after the request, so anything a person
 * still had to do over it has to be finished first - which is exactly what the page's
 * request says.
 *
 * @return whether a teardown is now in flight: true if this call scheduled it or found
 * one already scheduled, false if there was no access point to end or the teardown task
 * could not be created. The watchdog needs that answer to decide whether to ask again:
 * the restart waits behind `AP_TEARDOWN_FLUSH_MS`, and a failed schedule has to be
 * retried rather than latched off.
 */
bool end_setup_ap(const char *reason);
