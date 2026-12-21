export type SystemInfo = {
  deviceName: string,
  version: string,
  uptime: number,
  free_heap: number,
  wifi_ssid: string,
  wifi_rssi: number,
  eth_enabled: boolean,
  log_level: number,
  chip_model: number,
  nfc_connected: boolean,
  /** 0 PN532, 1 PN7160, 2 ST25R3916, 3 no reader. Paired with nfc_connected. */
  nfc_reader_type?: number,
  mqtt_connected: boolean,
  mqtt_error_code: number,
  mqtt_error_message?: string,
  backlog_max_size: number
};

export const systemInfo : SystemInfo = $state({
  deviceName: '',
  version: '',
  uptime: 0,
  free_heap: 0,
  wifi_ssid: '',
  wifi_rssi: 0,
  eth_enabled: false,
  log_level: 2,
  chip_model: 0,
  nfc_connected: false,
  mqtt_connected: false,
  mqtt_error_code: 0,
  backlog_max_size: 0
});

let sysinfoReady = $state(false);
let metricsReady = $state(false);

/** True once the first sysinfo frame (device identity) has arrived over WebSocket. */
export function isSysinfoReady() {
  return sysinfoReady;
}

/** True once the first metrics frame (uptime, heap, RSSI, MQTT/NFC) has arrived. */
export function isMetricsReady() {
  return metricsReady;
}

/**
 * Update system information from API response
 */
export function updateSystemInfo(newInfo : Partial<SystemInfo>) {
  if ('deviceName' in newInfo || 'version' in newInfo) {
    sysinfoReady = true;
  }
  if ('uptime' in newInfo || 'free_heap' in newInfo || 'mqtt_connected' in newInfo || 'nfc_connected' in newInfo) {
    metricsReady = true;
  }
  Object.assign(systemInfo, newInfo);
}


let loadingState = $state(false);

export function setLoadingState(value: boolean) {
  loadingState = value;
}

export function getLoadingState() {
  return loadingState;
}
