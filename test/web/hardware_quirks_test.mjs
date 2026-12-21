// Hardware-quirks Wi-Fi TX limit: config default, validation, application,
// and the Hardware settings control.
import fs from 'node:fs';
import path from 'node:path';

const REPO = path.resolve(import.meta.dirname, '..', '..');
const SRC = path.join(REPO, 'data', 'src');
const read = (...parts) => fs.readFileSync(path.join(...parts), 'utf8');

let checks = 0;
const assert = (cond, msg) => {
  checks++;
  if (!cond) {
    console.error(`FAIL: ${msg}`);
    process.exitCode = 1;
  }
};

const config = read(REPO, 'main', 'include', 'config.hpp');
assert(/bool wifiTxPowerLimitEnabled = true;/.test(config),
  'Wi-Fi TX power limit defaults on');
assert(/uint8_t wifiTxPowerDbm = 11;/.test(config),
  'Wi-Fi TX power limit defaults to 11 dBm');

const manager = read(REPO, 'main', 'ConfigManager.cpp');
assert(/F\("misc", misc_config_t, wifiTxPowerLimitEnabled, Bool\)/.test(manager),
  'Wi-Fi TX limit flag is persisted in misc config');
assert(/F\("misc", misc_config_t, wifiTxPowerDbm, U8\)/.test(manager),
  'Wi-Fi TX ceiling is persisted in misc config');

const web = read(REPO, 'main', 'WebServerManager.cpp');
assert(/keyStr == "wifiTxPowerDbm"/.test(web) &&
  /Wi-Fi TX power limit must be 11 or 14 dBm/.test(web),
  'API rejects unsupported Wi-Fi TX ceilings');

const lock = read(REPO, 'main', 'HomeKitLock.cpp');
assert(/wifiTxLimitEnabled/.test(lock) && /wifiTxLimitDbm/.test(lock) &&
  /esp_wifi_set_max_tx_power/.test(lock),
  'station Wi-Fi path applies the configured TX limit');

const main = read(REPO, 'main', 'main.cpp');
assert(/apply_wifi_tx_power_limit\(misc\.wifiTxPowerLimitEnabled, misc\.wifiTxPowerDbm\)/.test(main),
  'setup AP path applies the configured TX limit');

const appHardware = read(SRC, 'lib', 'components', 'AppHardware.svelte');
assert(/Hardware quirks/.test(appHardware), 'Hardware settings has a Hardware quirks section');
assert(/bind:checked=\{config\.wifiTxPowerLimitEnabled\}/.test(appHardware),
  'Hardware settings exposes the Wi-Fi TX limit flag');
assert(/wifiTxPowerDbm/.test(appHardware) && /11 dBm \(default\)/.test(appHardware) &&
  /14 dBm/.test(appHardware),
  'Hardware settings exposes the 11/14 dBm ceiling');

const types = read(SRC, 'lib', 'types', 'api.ts');
assert(/wifiTxPowerLimitEnabled: boolean;/.test(types) &&
  /wifiTxPowerDbm: number;/.test(types),
  'MiscConfig type carries the Wi-Fi TX limit fields');

console.log(`${checks} checks, ${process.exitCode ? 1 : 0} failures`);
