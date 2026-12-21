// Read-only synthetic UI fixture for visual work without a board.
//
//   (cd data && bun run build --outDir /tmp/eqiva-ui-build)
//   bun test/web/ui_fixture.mjs --dist /tmp/eqiva-ui-build --port 4173
//
// Then open http://localhost:4173/ or add `?fixture=<scenario>` to any route:
// locked (default), unregistered, pending, calibration, moving, waiting, jammed,
// unknown, never. All data is synthetic; POST/PUT/DELETE cannot change device data.
// Open /__browser_test.html for the proper-browser test harness (see BROWSER_TEST.md).
// It is not part of the shipped app and the *_test.mjs suite does not run it.

import { join, extname } from 'node:path';

const args = process.argv.slice(2);
const arg = (name, fallback) => {
  const i = args.indexOf(`--${name}`);
  return i >= 0 && args[i + 1] ? args[i + 1] : fallback;
};
const root = arg('dist', join(import.meta.dirname, '..', '..', 'data', 'dist'));
const port = Number(arg('port', '4173'));

const misc = {
  deviceName: 'Front Door', setupCode: '46637726', hk_key_color: 1,
  lockAlwaysLock: false, lockAlwaysUnlock: false, hkAuthPrecomputeEnabled: true,
  proxBatEnabled: false, btrLowStatusThreshold: 20, webAuthEnabled: false,
  webHttpsEnabled: false, webUsername: '', webPassword: '', otaPasswd: '',
  nfcReaderType: 0, nfcPinsPreset: 255, nfcGpioPins: [5, 18, 19, 23],
  nfcIrqPin: -1, nfcVenPin: -1, nfcFastPollingEnabled: false,
  ethernetEnabled: false, ethActivePreset: 255, ethPhyType: 0, ethSpiBus: 1,
  ethRmiiConfig: [0, -1, -1, -1, 0], ethSpiConfig: [20, -1, -1, -1, -1, -1, -1],
  overrideStrappingRestriction: false, controlPin: 255, hsStatusPin: 255,
  bleTxPowerDbm: 9, wifiTxPowerLimitEnabled: true, wifiTxPowerDbm: 11,
  apOnWifiLossEnabled: true, apOnWifiLossGraceSeconds: 120,
  apPortalTimeoutSeconds: 300, keypadEnabled: true, keypadLayout: 0,
  keypadRowPins: [39, 40, 41, 42, 45], keypadColumnPins: [46, 47, 48, 255],
  keypadActiveLevel: 0, keypadDebounceTicks: 3, keypadDoorbellKey: 0,
  keypadMinCodeLength: 4, keypadMaxCodeLength: 8, keypadMaxCodes: 16
};

const mqtt = {
  mqttBroker: '192.168.1.20', mqttPort: 1883, mqttUsername: 'homeassistant',
  mqttPassword: '', mqttClientId: 'front-door', lwtTopic: 'homekey/lock/status',
  hkTopic: 'homekey/lock/homekey', lockStateTopic: 'homekey/lock/state',
  lockStateCmd: 'homekey/lock/set', lockCStateCmd: 'homekey/lock/current',
  lockTStateCmd: 'homekey/lock/target', btrLvlCmdTopic: 'homekey/lock/battery',
  hkAltActionTopic: 'homekey/lock/alt_action', lockCustomStateTopic: '',
  lockCustomStateCmd: '', lockEnableCustomState: false, hassMqttDiscoveryEnabled: true,
  nfcTagNoPublish: false, useSSL: false, allowInsecure: false,
  customLockStates: {}, customLockActions: {}
};

const hkinfo = {
  group_identifier: '0011223344556677',
  unique_identifier: '8899AABBCCDDEEFF',
  paired: true,
  controllers: [{
    id: '36423146324138432D304434452D344633312D394137372D313233343536373839304142',
    admin: true
  }],
  issuers: [{ issuerId: '1122334455667788', endpoints: [{ endpointId: 'AABBCCDDEEFF0011' }] }]
};

const actions = {
  nfcNeopixelPin: 8, neoPixelType: 5,
  neopixelSuccessColor: [[0, 0], [1, 200], [2, 80]],
  neopixelFailureColor: [[0, 255], [1, 20], [2, 20]],
  neopixelTagEventColor: [[0, 0], [1, 100], [2, 255]],
  neopixelSuccessTime: 1000, neopixelFailTime: 1000, neopixelTagEventTime: 1000,
  nfcSuccessPin: 255, nfcFailPin: 255, tagEventPin: 255,
  nfcSuccessTime: 1000, nfcFailTime: 1000, tagEventTimeout: 1000,
  nfcSuccessHL: true, nfcFailHL: true, tagEventHL: true,
  hkAltActionInitPin: 255, hkAltActionInitLedPin: 255, hkAltActionInitTimeout: 5000,
  hkAltActionPin: 255, hkAltActionTimeout: 1000, hkAltActionGpioState: 0,
  gpioActionPin: 255, gpioActionLockState: true, gpioActionUnlockState: false,
  gpioActionMomentaryEnabled: 0, gpioActionMomentaryTimeout: 5000,
  hkGpioControlledState: false
};

const baseStatus = {
  registered: true, credentialConfirmed: true, pendingPairing: false,
  pairingInProgress: false, credentialSuspect: false, linkUp: false,
  calibrationNeeded: false, address: '00:1A:22:18:44:E2', userId: 2,
  verifiedState: 1, inMotion: false, verifiedAgeMs: 14000, pollIntervalSec: 300,
  autoActuation: true, persistentLink: false, cccdMode: 'auto', bootId: 42,
  lastJob: {
    trigger: 1, stage: 'disconnect', error: 'ok', lockStatus: 3, commandSent: false,
    writeSkipped: false, motionSeen: false,
    timingsMs: { total: 3210, scan: 300, connect: 900, discover: 200, subscribe: 50, sessionInit: 400, action: 1000, close: 360 },
    notifyFragments: 3, bleRssi: -66
  },
  counters: { jobsRun: 42, jobsFailed: 0, jobsDropped: 0, commandsSent: 5, writesSkipped: 2 }
};

const sysinfo = {
  type: 'sysinfo', deviceName: 'Front Door', version: 'v0.2',
  wifi_ssid: 'Home Wi-Fi', eth_enabled: false, chip_model: 9,
  log_level: 2, backlog_max_size: 1000
};
const metrics = {
  type: 'metrics', uptime: 183845000, free_heap: 143360, wifi_rssi: -57,
  nfc_connected: true, nfc_reader_type: 0, mqtt_connected: true, mqtt_error_code: 0
};

function statusFor(req) {
  const referer = new URL(req.headers.get('referer') || 'http://localhost/');
  const cookie = (req.headers.get('cookie') || '').match(/fixture=([^;]+)/)?.[1];
  const scenario = referer.searchParams.get('fixture') || cookie || 'locked';
  const s = structuredClone(baseStatus);
  if (scenario === 'unregistered')
    Object.assign(s, { registered: false, credentialConfirmed: false, verifiedState: 3, address: undefined, userId: undefined, counters: { jobsRun: 0, jobsFailed: 0, jobsDropped: 0 } });
  if (scenario === 'pending')
    Object.assign(s, { registered: false, credentialConfirmed: false, pendingPairing: true, verifiedState: 3, address: undefined, userId: undefined });
  if (scenario === 'calibration')
    Object.assign(s, { calibrationNeeded: true, calibrationReason: 'unknown-reads', calibrationUnknownReads: 5, verifiedState: 3 });
  if (scenario === 'moving') Object.assign(s, { inMotion: true, requestedTarget: 0 });
  if (scenario === 'waiting') Object.assign(s, { requestedTarget: 0 });
  if (scenario === 'jammed') Object.assign(s, { verifiedState: 2 });
  if (scenario === 'unknown') Object.assign(s, { verifiedState: 3 });
  if (scenario === 'never') Object.assign(s, { verifiedState: -1 });
  return s;
}

let stats = { statusRequests: 0, mainJs: 0, runtimeJs: 0, jsqrJs: 0, css: 0, stalledJs: 0 };
let testConfig = { delayStatusMs: 0, stallMainJsOnce: false };
const json = (data, init = {}) =>
  new Response(JSON.stringify(data), {
    ...init,
    headers: { 'Content-Type': 'application/json', 'Cache-Control': 'no-store', ...(init.headers ?? {}) }
  });
const ok = (data) => json({ success: true, data });
const mime = {
  '.js': 'text/javascript', '.css': 'text/css', '.html': 'text/html',
  '.svg': 'image/svg+xml', '.png': 'image/png', '.json': 'application/json'
};

const server = Bun.serve({
  hostname: '127.0.0.1',
  port,
  async fetch(req, srv) {
    const url = new URL(req.url);
    if (url.pathname === '/ws')
      return srv.upgrade(req) ? undefined : new Response('Upgrade required', { status: 400 });

    if (url.pathname === '/__browser_test.html')
      return new Response(Bun.file(join(import.meta.dirname, 'browser_test.html')), {
        headers: { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' }
      });
    if (url.pathname === '/__test/reset' || url.pathname === '/__test/config' || url.pathname === '/__test/stats') {
      if (url.pathname === '/__test/stats' && req.method === 'GET') return json(stats);
      if (req.method !== 'POST') return json({ error: 'POST only' }, { status: 405 });
      const body = (await req.json().catch(() => ({}))) ?? {};
      if (url.pathname === '/__test/reset') {
        stats = { statusRequests: 0, mainJs: 0, runtimeJs: 0, jsqrJs: 0, css: 0, stalledJs: 0 };
        testConfig = { delayStatusMs: 0, stallMainJsOnce: false };
      }
      if (url.pathname !== '/__test/stats') Object.assign(testConfig, body);
      return json({ stats, testConfig });
    }

    if (req.method !== 'GET') return json({ success: false, error: 'Read-only visual fixture' }, { status: 405 });

    if (url.pathname === '/eqiva/status') {
      stats.statusRequests++;
      if (testConfig.delayStatusMs) await Bun.sleep(testConfig.delayStatusMs);
      return json(statusFor(req));
    }
    if (url.pathname === '/config') {
      const type = url.searchParams.get('type');
      return ok({ misc, mqtt, hkinfo, actions }[type] ?? {});
    }
    if (url.pathname === '/eth_get_config')
      return ok({ supportedChips: [], boardPresets: [], ethEnabled: false, numSpiBuses: 2 });
    if (url.pathname === '/nfc_get_presets') return ok({ presets: [] });
    if (url.pathname === '/certificates') return ok({});
    if (url.pathname === '/captive_portal_config')
      return ok({ ...misc, wifiSsid: '', wifiPassword: '', accessPointPassword: '' });

    const asset = url.pathname.startsWith('/assets/') ? url.pathname : '/index.html';
    if (asset.endsWith('.js')) {
      if (asset.includes('rolldown-runtime')) stats.runtimeJs++;
      else if (asset.includes('jsqr')) stats.jsqrJs++;
      else if (asset.includes('validate-routes')) { /* orphan dev chunk, not requested */ }
      else stats.mainJs++;
    }
    if (asset.endsWith('.css')) stats.css++;

    const file = Bun.file(join(root, `${asset}.gz`));
    if (!(await file.exists())) return new Response('Not found', { status: 404 });
    const isMainJs = asset.endsWith('.js') && !asset.includes('jsqr') && !asset.includes('rolldown-runtime');
    if (testConfig.stallMainJsOnce && isMainJs) {
      testConfig.stallMainJsOnce = false;
      stats.stalledJs++;
      await Bun.sleep(12000);
    }
    return new Response(file, {
      headers: {
        'Content-Encoding': 'gzip',
        'Content-Type': mime[extname(asset)] ?? 'application/octet-stream',
        'Cache-Control': 'no-store'
      }
    });
  },
  websocket: {
    open(ws) {
      ws.send(JSON.stringify(sysinfo));
      ws.send(JSON.stringify(metrics));
    },
    message(ws, message) {
      if (String(message).includes('ping')) ws.send(JSON.stringify({ type: 'pong' }));
    }
  }
});

console.log(`Read-only UI fixture: http://localhost:${server.port} (dist: ${root})`);
