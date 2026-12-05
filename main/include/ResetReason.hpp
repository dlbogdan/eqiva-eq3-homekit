#pragma once

#include "esp_system.h"

/**
 * @brief Name for the reason this boot happened, and whether nobody asked for it.
 *
 * `esp_reset_reason()` answers only until the next reset, so the answer belongs next to
 * the running board, not only in the boot log: the boot log dies with the process that
 * produced it, and the WebSocket log backlog does not exist until the web server has
 * started (~10 s in), which is exactly the window containing the reset-reason line.
 * Measured 2026-12-05: a board rebooted three times over one morning, twice while it
 * was mid-session watching a commanded bolt motion, and nothing on the network said why.
 *
 * The tokens are the ones a bench script matches on, so keep them stable.
 */
inline const char *resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON:
      return "power-on";
    case ESP_RST_EXT:
      return "external-pin";
    case ESP_RST_SW:
      return "software";
    case ESP_RST_PANIC:
      return "panic";
    case ESP_RST_INT_WDT:
      return "interrupt-watchdog";
    case ESP_RST_TASK_WDT:
      return "task-watchdog";
    case ESP_RST_WDT:
      return "other-watchdog";
    case ESP_RST_DEEPSLEEP:
      return "deep-sleep";
    case ESP_RST_BROWNOUT:
      return "brownout";
    case ESP_RST_SDIO:
      return "sdio";
    default:
      return "unknown";
  }
}

/**
 * @brief True when the reset was not a power cycle, a boot or a deliberate restart.
 *
 * These are the ones that need a different fix each: a panic is a bug in this code, a
 * watchdog is this code failing to yield or the radio failing to answer, a brownout is
 * the supply.
 */
inline bool resetReasonUnexpected(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_BROWNOUT:
      return true;
    default:
      return false;
  }
}
