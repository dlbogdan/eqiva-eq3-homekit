// Host checks for the persistent-link opt-in: the setting is persisted in NVS,
// goes through /eqiva/settings as JSON, and the lock page must state both hard
// costs before enabling it - lock battery drain and loss of the phone app (or
// any other central) as a backup way to control the door.
//
// Run it: scripts/check-web-eq3.sh          (or: bun test/web/persistent_link_test.mjs)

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

// ----------------------------------------------------------- service call shape
const svcSrc = read(SRC, 'lib/services/eqiva.ts');
const svc = new Function(`${transpile(svcSrc)} return { eqivaPersistentLink };`)();

for (const enabled of [true, false]) {
  const calls = [];
  globalThis.fetch = async (url, init = {}) => {
    calls.push([String(url), init.method ?? 'GET', init.headers?.['Content-Type'] ?? '', init.body ?? '']);
    return { ok: true, status: 200, json: async () => ({ success: true, persistentLink: enabled }) };
  };
  const ack = await svc.eqivaPersistentLink(enabled);
  assert(calls.length === 1 && calls[0][0] === '/eqiva/settings' && calls[0][1] === 'POST',
    'the toggle is one relative POST to /eqiva/settings');
  assert(calls[0][2] === 'application/json', 'the body is JSON, not form-encoded');
  assert(calls[0][3] === JSON.stringify({ persistentLink: enabled }),
    'only persistentLink is sent, keeping the settings block untouched');
  assert(ack.persistentLink === enabled, 'the board answer is read back');
}
assert(read(SRC, 'lib/services/eqiva.ts').includes('persistentLink: boolean'),
  'EqivaStatus must declare persistentLink');

// ------------------------------------------------------------- firmware + NVS
const storeHpp = read(REPO, 'main', 'include', 'EqivaStore.hpp');
const controller = read(REPO, 'main', 'EqivaController.cpp');
const web = read(REPO, 'main', 'WebServerManager.cpp');
assert(/uint8_t persistentLink\s*=\s*0;/.test(storeHpp),
  'EqivaStore::Settings must persist persistentLink, defaulting off');
assert(storeHpp.includes('static_assert(sizeof(Settings) == 8'),
  'the NVS Settings blob layout must stay compatible with firmware that had reserved zero');
assert(controller.includes('initialSettings.persistentLink') &&
  controller.includes('m_store.saveSettings(settings)'),
  'the controller must restore persistentLink at boot and save it on change');
const setterStart = controller.indexOf('void EqivaController::setPersistentConnection');
const setterEnd = controller.indexOf('void EqivaController::setCccdMode', setterStart);
const setter = controller.slice(setterStart, setterEnd);
assert(/phone app/.test(setter) && /batter/i.test(setter) && /drain/i.test(setter),
  'enabling the persistent link must warn in the log about battery drain and phone app');
assert(web.includes('.addBool("persistentLink", after.persistentLink)'),
  '/eqiva/settings must return the applied persistentLink value');

// ------------------------------------------------------------------- lock page
const page = read(SRC, 'lib/components/EqivaLinkSettings.svelte');
assert(page.includes('eqivaPersistentLink('), 'the page saves through the service');
assert(page.includes('checked={persistentLink}'), 'the page has a toggle bound to the board value');
assert(/batter/i.test(page) && /drain/i.test(page),
  'the toggle must warn about lock battery drain');
assert(/phone.?app/i.test(page) && /backup/i.test(page),
  'the toggle must warn that the phone app cannot be used as a backup');
assert(/only one Bluetooth connection/i.test(page),
  'the page must explain why the phone app cannot connect while the link is held');
assert(/alert-warning/.test(page) && /role="alert"/.test(page),
  'the two warnings must be shown as a warning alert');
assert(/confirm\(/.test(page), 'enabling must require an explicit confirmation');
assert(!/persistentLink.*fetch\(/.test(page), 'the page must not hand-roll the settings request');

console.log(`${checks} checks, 0 failures`);
