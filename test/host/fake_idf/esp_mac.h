#pragma once

#include <cstdint>

enum esp_mac_type_t {
  ESP_MAC_WIFI_STA = 0,
  ESP_MAC_BT = 1,
};

inline void esp_read_mac(uint8_t* mac, esp_mac_type_t) {
  for (int i = 0; i < 6; ++i) mac[i] = static_cast<uint8_t>(0x11 * (i + 1));
}
