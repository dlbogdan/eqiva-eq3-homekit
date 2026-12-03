#pragma once

/**
 * @brief Close the setup access point and restart the board: onboarding is over.
 *
 * Defined in main.cpp. An event, never a clock, and now also never an inference: the
 * only caller is the explicit POST /setup/finish, sent by the page that already holds
 * the board's home-network address (WebServerManager.cpp). The access point's own
 * address stops answering shortly after that request, so anything a person still had
 * to do over it has to be finished first - which is exactly what the page's request
 * says.
 */
void end_setup_ap(const char *reason);
