// Host checks for the lock page's poll-interval control: the setting that decides how
// often the board wakes the lock, and therefore how much radio the board uses on its
// own. Same method as handoff_flow_test.mjs - the shipped files are loaded and run, and
// what is asserted about the page itself is what is decidable from its source.
//
// Run it: scripts/check-web-eq3.sh          (or: bun test/web/poll_interval_test.mjs)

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
const transpile = (body) =>
  ts.transpileModule(body, { compilerOptions: { target: ts.ScriptTarget.ESNext } })
    .outputText.replace(/^\s*import .*?;$/gm, '').replace(/^export\s+/gm, '');

// ------------------------------------------------- the decision behind the field
const judgeSrc = fs.readFileSync(path.join(SRC, 'lib/utils/pollInterval.ts'), 'utf8');
const judge = new Function(`${transpile(judgeSrc)}
  return { judgePollInterval, pollIntervalSaved, pollIntervalShown, POLL_INTERVAL_MAX };`)();

for (const [text, wantValid, wantSeconds] of [
  ['0', true, 0],            // command-only: a legal answer, not an empty field
  ['300', true, 300],
  [' 300 ', true, 300],      // typed with a stray space
  ['59', true, 59],
  ['65535', true, 65535],    // the endpoint's uint16_t ceiling
  ['65536', false, 0],
  ['99999', false, 0],
  ['123456', false, 0],      // more digits than the field admits
  ['-1', false, 0],
  ['', false, 0],
  ['5 min', false, 0],
  ['3.5', false, 0],
]) {
  const got = judge.judgePollInterval(text);
  checks += 1;
  if (got.valid !== wantValid) throw new Error(`"${text}" valid=${got.valid}, wanted ${wantValid}`);
  if (wantValid && got.seconds !== wantSeconds) {
    throw new Error(`"${text}" parsed to ${got.seconds}, wanted ${wantSeconds}`);
  }
}
console.log('poll interval: the field accepts 0-65535 and refuses what the board would wrap');

assert(judge.judgePollInterval('0').note.includes('only read when someone asks'),
  '0 says what it means: no polling, not an empty value');
assert(judge.judgePollInterval('30').note.toLowerCase().includes('wakes'),
  'a sub-minute interval warns: every poll is a session with a sleeping lock');
assert(judge.judgePollInterval('300').note.includes('3 s'),
  'the cost of a session is stated where the interval is chosen');
assert(judge.judgePollInterval('3600').note === '', 'an hour needs no warning');
assert(judge.judgePollInterval('300', true).note === 'Saving\u2026', 'a save in flight is shown');
assert(judge.judgePollInterval('', true).valid === false, 'saving is never implied for an invalid value');
assert(judge.pollIntervalSaved(0).includes('off') && judge.pollIntervalSaved(300).includes('300'),
  'the answer names the value the board kept');
assert(judge.pollIntervalShown(null) === '' && judge.pollIntervalShown(0) === 'board: off',
  'the hint distinguishes "not read yet" from "polling off"');
console.log('poll interval: the note says the cost, not just the range');

// --------------------------------------------------- the call to the board itself
const svcSrc = fs.readFileSync(path.join(SRC, 'lib/services/eqiva.ts'), 'utf8');
const svc = new Function(`${transpile(svcSrc)}
  return { eqivaPollInterval, getEqivaStatus };`)();

async function withFetch(response) {
  const calls = [];
  globalThis.fetch = async (url, init = {}) => {
    calls.push([String(url), init.method ?? 'GET', init.headers?.['Content-Type'] ?? '', init.body ?? '']);
    return response;
  };
  return calls;
}

let calls = await withFetch({ ok: true, status: 200, json: async () => ({ success: true, pollIntervalSec: 900 }) });
let ack = await svc.eqivaPollInterval(900);
assert(calls.length === 1 && calls[0][0] === '/eqiva/settings' && calls[0][1] === 'POST',
  'the interval is one relative POST: it has to work over the access point too');
assert(calls[0][2] === 'application/json', 'the body is JSON: a form body is answered 400 by this board');
assert(calls[0][3] === JSON.stringify({ pollIntervalSec: 900 }), 'only the interval is sent, not the whole settings block');
assert(ack.pollIntervalSec === 900, 'the board is read back rather than assumed');
console.log('poll interval: one relative JSON POST, the board\'s answer taken as the truth');

calls = await withFetch({ ok: false, status: 400, json: async () => ({ success: false, error: 'pollIntervalSec must be 0-65535' }) });
let thrown = '';
try {
  await svc.eqivaPollInterval(70000);
} catch (err) {
  thrown = err.message;
}
assert(thrown === 'pollIntervalSec must be 0-65535', 'the board\'s reason is shown, never replaced');

// ------------------------------------------------------------- the page itself
const page = fs.readFileSync(path.join(SRC, 'lib/components/EqivaLinkSettings.svelte'), 'utf8');
assert(page.includes('judgePollInterval(intervalText'), 'the page asks the tested decision, it does not re-derive one');
assert(page.includes('eqivaPollInterval('), 'the page saves through the service, not a hand-rolled fetch');
assert(page.includes('{#if status?.registered}'), 'the interval belongs to a registered lock: nothing to poll otherwise');
assert(/disabled=\{[^}]*interval\.valid[^}]*\}/.test(page), 'Apply cannot fire on text the decision refuses');
assert(/disabled=\{[^}]*shownInterval === interval\.seconds[^}]*\}/.test(page),
  'Apply is inert when the number already matches the board: no pointless session');

// The hand-over words were deleted on 2026-12-04 as redundant: the card replaced the
// pairing card permanently once a lock was registered, on every later visit, over the
// LAN, and it repeated both the "Registered: address - user id N" alert inside the
// pairing card and the captive portal's own continue link.
for (const gone of ['Lock registered', 'stays up until that page is opened', 'justRegistered']) {
  assert(!page.includes(gone), `the redundant card stays deleted: ${gone}`);
}
const pairingPage = fs.readFileSync(path.join(SRC, 'lib/components/EqivaPairing.svelte'), 'utf8');
assert(pairingPage.includes('Registered. The lock assigned user id'),
  'the registration verdict is still reported, in the pairing card, from the job that produced it');
console.log('lock page: the standing hand-over card is gone, the verdict is not');

console.log(`${checks} checks, 0 failures`);
