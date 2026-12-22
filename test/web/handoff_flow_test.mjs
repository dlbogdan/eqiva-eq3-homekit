// Host checks for the Wi-Fi hand-over: the part of the product that has failed most often
// at the door, and the part with no browser here to click it. It is not a mock and not a
// model - it loads the files that ship (`data/src/**`) and runs them, which is what caught,
// without a phone: the hand-over address being taken from the URL instead of the board's
// reply, the countdown navigating inside iOS's captive window, and the continue link sitting
// on `/` where the access point's route table serves the app only at `/eqiva`.
//
// Run it: scripts/check-web-eq3.sh          (or: bun test/web/handoff_flow_test.mjs)
//
// Method, and its limit: the shipped TypeScript is transpiled and its own logic is called
// with dependencies injected (fetch, navigate, wait). The Svelte pages cannot be rendered -
// there is no DOM here - so what is asserted about them is what is decidable from their
// source: which derived values compute to, what the page can and cannot do to the browser,
// and the words it shows. That is deliberate: those are exactly the properties the failures
// violated. If you are about to rewrite this with a browser framework, note that the board
// being tested here is a phone inside a Captive Network Assistant window, which no headless
// browser in this repo reproduces.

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

const micro = () => Promise.resolve();
let checks = 0;
const assert = (cond, msg) => {
  checks += 1;
  if (!cond) throw new Error(msg);
};
const transpile = (body) =>
  ts.transpileModule(body, { compilerOptions: { target: ts.ScriptTarget.ESNext } })
    .outputText.replace(/^\s*import .*?;$/gm, '').replace(/^export\s+/gm, '');

// ------------------------------------------------------- the hand-over itself
// The shipped service, run against a stubbed fetch: POST the finish, take the address
// from the reply, poll that address, move on the first 204.
const svcSrc = fs.readFileSync(path.join(SRC, 'lib/services/setupHandoff.ts'), 'utf8');
const svc = new Function('AbortSignal', `${transpile(svcSrc)}
  return { runSetupHandoff, READY_POLL_LIMIT };`)(AbortSignal);

globalThis.AbortSignal.timeout = (ms) => ({ ms });

function handoffHarness(answers) {
  const calls = [];
  const navigated = [];
  const waits = [];
  let phase = 'idle';
  let polls = 0;
  const out = svc.runSetupHandoff({
    fetch: async (url, init = {}) => {
      calls.push([String(url), init.method ?? 'GET']);
      const next = answers.shift();
      if (next === 'timeout') throw new TypeError('network timeout');
      return next;
    },
    navigate: (url) => navigated.push(url),
    wait: async (ms) => { waits.push(ms); await micro(); },
    onPolls: (n) => { polls = n; },
    onPhase: (p, boardUrl) => { phase = p; },
  });
  return { out, calls, navigated, waits, get phase() { return phase; }, get polls() { return polls } };
}

const LAN = 'http://10.9.30.144/';
const ok204 = { status: 204, ok: true, json: async () => ({}) };
const accepted = { ok: true, status: 200, json: async () => ({ success: true, boardUrl: LAN }) };

let h = await handoffHarness([accepted, 'timeout', 'timeout', ok204]);
let r = await h.out;
assert(JSON.stringify(h.calls[0]) === JSON.stringify(['/setup/finish', 'POST']), 'the finish is one relative POST');
assert(h.calls.slice(1).every(([u, m]) => m === 'GET' && u === LAN + 'setup/ready'), 'polls are GETs on the address the board named');
assert(JSON.stringify(h.navigated) === JSON.stringify([LAN + 'eqiva']),
  'navigates exactly once, on the first 204, to the lock page');
assert(r.phase === 'waiting' && r.polls === 3, `polling stops at the answer, saw ${r.polls}`);
console.log('hand-over: POST then 3 failed polls, navigated once');

h = await handoffHarness([accepted, ...Array(60).fill('timeout')]);
r = await h.out;
assert(h.navigated.length === 0, 'never navigates to an address that does not answer');
assert(r.phase === 'gaveUp' && r.polls === svc.READY_POLL_LIMIT, `gives up after ${svc.READY_POLL_LIMIT} polls, saw ${r.polls}`);
assert(r.boardUrl === LAN, 'the address stays on screen when it gives up');
console.log(`hand-over: gave up after ${r.polls} polls with the address kept`);

h = await handoffHarness([{ ok: false, status: 409, json: async () => ({ error: 'The board is not on your network yet' }) }]);
r = await h.out;
assert(r.phase === 'refused' && r.message === 'The board is not on your network yet', 'the board reason is shown, not invented');
assert(h.calls.length === 1 && h.navigated.length === 0, 'a refusal polls nothing and navigates nowhere');

h = await handoffHarness([{ ok: true, status: 200, json: async () => ({ success: true }) }]);
r = await h.out;
assert(r.phase === 'refused' && r.message === 'The board did not say where to continue.',
  'an accepted finish with no address is an error, not an empty poll target');

h = await handoffHarness([{ ok: true, status: 200, json: async () => ({ boardUrl: 'http://10.9.30.144' }) }, ok204]);
r = await h.out;
assert(h.calls[1][0] === 'http://10.9.30.144/setup/ready', 'a bare address still yields a sane poll target');
assert(JSON.stringify(h.navigated) === JSON.stringify(['http://10.9.30.144/eqiva']),
  'a bare address still lands on the lock page');

// ------------------------------------------------- the page that offers the tap
const portalSrc = fs.readFileSync(path.join(SRC, 'routes/captive-portal/index.svelte'), 'utf8');
const portalBody = portalSrc.match(/<script lang="ts">([\s\S]*?)<\/script>/)[1];

// Nothing on this page moves the browser by itself: a scripted navigation stays inside
// iOS's captive window (measured on the phone, 2026-12-03), and it pre-empts the only
// thing that leaves it, a tap.
const navigations = portalBody.match(/window\.location\.(?:replace|assign|href\s*=)/g) ?? [];
assert(JSON.stringify(navigations) === JSON.stringify(['window.location.replace']),
  `the only scripted navigation left is the reload after a save, saw ${JSON.stringify(navigations)}`);
assert(/setTimeout\(\(\) => window\.location\.replace\(next\)/.test(portalBody), 'the reload after a save is deferred, as measured necessary');
for (const gone of ['HAND_OFF_SECONDS', 'continueIn', 'continueError', 'SetupContinue', 'setInterval']) {
  assert(!portalBody.includes(gone), `${gone} is gone from the landing page`);
}
const timers = portalBody.match(/setTimeout\(/g) ?? [];
assert(timers.length === 1, `the page holds one timer, the deferred reload, saw ${timers.length}`);

const apOriginSrc = portalBody.match(/const apOrigin = \$derived\(([\s\S]*?)\);/)[1].trim();
const apOrigin = new Function('apHost', `return (${apOriginSrc});`);
const cuLine = portalBody.split('\n').find((l) => l.startsWith('\tconst continueUrl = $derived('));
const continueUrl = new Function('apOrigin', `return (${cuLine.trim()
  .replace(/^const continueUrl = \$derived\(/, '').replace(/\);$/, '')});`);
assert(apOrigin('192.168.4.1') === 'http://192.168.4.1', 'a bare address gains a scheme');
assert(continueUrl(apOrigin('http://192.168.4.1')) === 'http://192.168.4.1/eqiva?continue=1',
  'the tap goes to the app, on the path the access point serves the app on');
assert(continueUrl('') === '', 'no link when nobody served the page over an access point');
const continueLink = portalSrc.match(/<a\b[^>]*href=\{continueUrl\}[^>]*>/)?.[0] ?? '';
assert(continueLink.includes('target="_blank"'), 'Continue is a native browser tap even when the AP address is the current origin');

// The save reload stays on its own origin and carries both addresses.
const submitSrc = portalBody.match(/const result = await saveCaptivePortalConfig\(payload\);\s*if \(result\.success\) \{([\s\S]*?)\n\t\t\t\} else \{/)[1];
let captured = null;
const saveFlow = new Function('result', 'window', 'URLSearchParams', 'setTimeout',
  `let acquiredIP = '', apHost = '', saved = false;\n   ${submitSrc}\n   return () => ({ acquiredIP, apHost, saved });`);
const win = (route) => ({ location: { pathname: route, replace: (url) => { captured = url; } } });
saveFlow({ success: true, data: { ip_addr: '10.9.30.144', ap_url: 'http://192.168.4.1' } },
  win('/captive-portal'), URLSearchParams, (fn) => fn());
await micro();
assert(captured === '/captive-portal?joined=1&ip=10.9.30.144&ap=http%3A%2F%2F192.168.4.1',
  'the reload stays on this origin and carries both addresses');
captured = null;
saveFlow({ success: true, data: { ip_addr: '0.0.0.0', ap_url: 'http://192.168.4.1' } },
  win('/captive-portal'), URLSearchParams, (fn) => fn());
await micro();
assert(captured === null, 'no reload and no link without a lease: the access point stays up');
console.log('landing page: one tap, straight to the app; no scripted navigation');

// ------------------------------------- the app picks the hand-over up on load
const hooksSrc = fs.readFileSync(path.join(SRC, 'routes/hooks.ts'), 'utf8');
assert(!hooksSrc.includes("navigate('/eqiva')") && !hooksSrc.includes('/eqiva/status'),
  'Overview stays reachable without a registered lock: the root hook does not redirect');
const branch = hooksSrc.match(/async beforeLoad\(\{ meta, pathname \}\) \{([\s\S]*?)setLoadingState\(true\);/)[1];
const continueBranch = new Function('window', 'startSetupHandoff', 'navigate', 'pathname', 'meta',
  `${branch} return 'loaded-page';`);
for (const [search, pathname, expect] of [['?continue=1', '/eqiva', 'hand-off'],
                                          ['?continue=1', '/', 'hand-off'],
                                          ['', '/', 'loaded-page'],
                                          ['', '/eqiva', 'skipped-to-that-page']]) {
  let started = false;
  const got = continueBranch({ location: { search } }, () => { started = true; }, () => {}, pathname, {});
  if (expect === 'hand-off') {
    assert(started && got === undefined, 'continue=1 starts the hand-over and loads no page data');
  } else if (expect === 'loaded-page') {
    assert(!started && got === 'loaded-page', 'a plain / loads its dashboard data as before');
  } else {
    assert(!started && got === undefined, 'a plain /eqiva load is left to its own page');
  }
}
console.log('app: ?continue=1 starts the hand-over instead of loading any page data');

const layoutSrc = fs.readFileSync(path.join(SRC, 'routes/layout.svelte'), 'utf8');
assert(layoutSrc.includes("{#if setupHandoff.phase !== 'idle'}") && layoutSrc.includes('<SetupHandoff />'),
  'the app renders the hand-over in place of the page it was asked for, on whichever path carried it');
assert(layoutSrc.includes("setupHandoff.phase !== 'idle'"),
  'the nav is hidden mid-hand-over: those pages are not served over the access point');
const indexSrc = fs.readFileSync(path.join(SRC, 'routes/index.svelte'), 'utf8');
assert(!indexSrc.includes('SetupHandoff'), 'the dashboard itself stays what it was');

// ------------------------------------------- the interim page says very little
// Chosen by the owner after the first successful phone run: the page is read for a few
// seconds while a board reboots and a phone changes network.
const panelSrc = fs.readFileSync(path.join(SRC, 'lib/components/SetupHandoff.svelte'), 'utf8');
const waitingBranch = panelSrc.match(/\{:else if setupHandoff\.phase === 'waiting'\}([\s\S]*?)\{:else if/)[1];
const waitingWords = ((waitingBranch.replace(/\{[^}]*\}/g, ' ').replace(/<[^>]*>/g, ' '))
  .match(/[A-Za-z’'-]+/g) ?? []);
assert(waitingBranch.includes('Restarting on your network'), 'the waiting line is the chosen one');
assert(waitingWords.length <= 5, `the waiting line stays short, ${waitingWords.length} words: ${waitingWords.join(' ')}`);
assert(waitingBranch.includes('loading-spinner') && waitingBranch.includes('setupHandoff.boardUrl'),
  'a spinner and the address stay on screen while it waits');
for (const long of ['has to leave', 'which takes a few seconds', 'as soon as it answers']) {
  assert(!panelSrc.includes(long), `the old explanations stay removed: ${long}`);
}
assert(!layoutSrc.includes('Setup continues on your network'), 'no heading above the one line');
console.log(`interim page: waiting line is ${waitingWords.length} words, no heading`);

console.log(`${checks} checks, 0 failures`);
