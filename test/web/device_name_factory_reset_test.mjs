// Host checks for the unified Device Name setting and the Factory defaults
// maintenance action. The sanitizer here mirrors the firmware helper
// (main/include/DeviceIdentity.hpp, checked by device_name_test).

import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const REPO = path.join(import.meta.dirname, '..', '..');
const SRC = path.join(REPO, 'data', 'src');
const TS = path.join(SRC, '..', 'node_modules', 'typescript', 'lib', 'typescript.js');
if (!fs.existsSync(TS)) {
  console.error(`needs the front-end dependencies: bun install in data/ (looked in ${TS})`);
  process.exit(2);
}
const tsModule = await import(pathToFileURL(TS).href);
const ts = tsModule.default ?? tsModule;

let checks = 0;
const assert = (cond, msg) => {
  checks += 1;
  if (!cond) throw new Error(msg);
};
const read = (...parts) => fs.readFileSync(path.join(...parts), 'utf8');
const transpile = (body) =>
  ts.transpileModule(body, { compilerOptions: { target: ts.ScriptTarget.ESNext } })
    .outputText.replace(/^\s*import .*?;$/gm, '').replace(/^export\s+/gm, '');

// ----------------------------------------------------------- identifier rules
const utilSrc = read(SRC, 'lib/utils/deviceName.ts');
const util = new Function(`${transpile(utilSrc)} return { deviceIdentifier, trimDeviceName };`)();

assert(util.deviceIdentifier('Front Door') === 'Front-Door', 'spaces become hyphens');
assert(util.deviceIdentifier('  Front   Door  ') === 'Front-Door', 'whitespace runs collapse');
assert(util.deviceIdentifier('Front_Door#1') === 'Front-Door-1', 'unsupported characters become hyphens');
assert(util.deviceIdentifier('Front--Door') === 'Front-Door', 'repeated hyphens collapse');
assert(util.deviceIdentifier('-Front-') === 'Front', 'leading/trailing hyphens are trimmed');
assert(util.deviceIdentifier('!!!') === '', 'symbol-only names have no identifier');
assert(util.deviceIdentifier('Café Door') === 'Caf-Door', 'non-ASCII bytes act as separators');
assert(util.deviceIdentifier('a'.repeat(40)).length === 31, 'identifier is capped at 31 characters');
const spaced = util.deviceIdentifier('a'.repeat(30) + ' bbb');
assert(spaced.length <= 31 && !spaced.endsWith('-'), 'truncation never leaves a trailing hyphen');
assert(util.trimDeviceName('  Front Door  ') === 'Front Door', 'display-name trimming matches firmware');

// ------------------------------------------------------------------ API + UI
const appSystem = read(SRC, 'lib/components/AppSystem.svelte');
assert(appSystem.includes("import { factoryReset, rebootDevice, resetWifi, saveConfig, startConfigAP }"),
  'Settings imports the factory reset API');
assert(appSystem.includes('bind:value={config.deviceName}'),
  'Device Name is editable in Settings');
assert(appSystem.includes('id="settings-panel-network"') &&
  appSystem.indexOf('bind:value={config.deviceName}') > appSystem.indexOf('id="settings-panel-network"'),
  'Device Name lives in the Network tab');
assert(appSystem.includes('deviceIdentifier(config.deviceName') &&
  appSystem.includes('derivedIdentifier}.local') &&
  appSystem.includes('Apple Home / Home Assistant') &&
  appSystem.includes('MQTT client ID and topics do not change'),
  'Network tab previews the hostname and friendly name and states MQTT identity is stable');
assert(appSystem.includes('Factory defaults') &&
  appSystem.includes('eraseToFactoryDefaults') &&
  appSystem.includes('await factoryReset()'),
  'Maintenance tab has a confirmed Factory defaults action');
assert(/id="settings-panel-maintenance"[\s\S]*Factory defaults/.test(appSystem),
  'Factory defaults lives in the Maintenance tab');

const homeKit = read(SRC, 'lib/components/AppHomeKit.svelte');
assert(!homeKit.includes('bind:value={config.deviceName}'),
  'Apple Home no longer edits Device Name separately');
assert(homeKit.includes("p('/system')") && homeKit.includes('Settings → Network'),
  'Apple Home points Device Name at Settings -> Network');

const api = read(SRC, 'lib/services/api.ts');
assert(/export async function factoryReset\(\)[\s\S]*fetch\('\/factory_reset'[\s\S]*method: 'POST'/
  .test(api), 'factoryReset POSTs /factory_reset');
assert(api.includes('cache: \'no-store\''), 'factory reset request is not cached');

// ------------------------------------------------------------------- firmware
const web = read(REPO, 'main', 'WebServerManager.cpp');
assert(web.includes('{"/factory_reset", HTTP_POST, handleFactoryReset, this}'),
  '/factory_reset is registered with POST');
assert(web.includes('nvs_flash_erase()') && web.includes('esp_restart();'),
  'factory reset erases NVS and restarts');
assert(web.includes('deviceName') && web.includes('normalizeDisplayName') &&
  !web.includes('syncMqttIdentityWithDeviceName'),
  'misc save validates the unified name without rewriting MQTT topics');
const homeKitCpp = read(REPO, 'main', 'HomeKitLock.cpp');
assert(homeKitCpp.includes('WiFi.setHostname(hostname.c_str())') &&
  homeKitCpp.includes('homeSpan.begin(Category::Locks, displayName.c_str(), hostname.c_str()'),
  'HomeKit display name and hostname both derive from the unified name');
const configHpp = read(REPO, 'main', 'include', 'config.hpp');
assert(configHpp.includes('default_mqtt_identifier') &&
  configHpp.includes('std::string id = default_mqtt_identifier()') &&
  configHpp.includes('"HK-" + device_mac_suffix_string()'),
  'MQTT default client/topic identity is the stable MAC-based HK-<MAC> format');
const mqttCpp = read(REPO, 'main', 'MqttManager.cpp');
assert(mqttCpp.includes('device_display_name') &&
  mqttCpp.includes('device_hostname') &&
  mqttCpp.includes('device.addString("name", device_display_name.c_str())') &&
  mqttCpp.includes('fmt::format("http://{}.local", device_hostname)'),
  'HA discovery uses the friendly display name and hostname separately from MQTT identity');

console.log(`${checks} checks, 0 failures`);
