// Guard the shared lock-status request path. The classic board has a single HTTP
// task and a small socket pool: duplicate or overlapping /eqiva/status requests
// pile up when the board is slow, which is what caused endless "Checking…" and
// made the board look crashed while browsing.
import fs from 'node:fs';
import path from 'node:path';

const REPO = path.join(import.meta.dirname, '..', '..');
const SRC = path.join(REPO, 'data', 'src');
const read = (...parts) => fs.readFileSync(path.join(...parts), 'utf8');
let checks = 0;
const assert = (cond, msg) => {
  checks += 1;
  if (!cond) throw new Error(msg);
};

const store = read(SRC, 'lib/stores/eqivaStatus.svelte.ts');
assert(store.includes('if (inFlight) return inFlight;'),
  'concurrent status callers share one in-flight request');
assert(store.includes('new AbortController()') && store.includes('setTimeout(() => controller.abort()'),
  'a stalled status request is aborted by a timeout');
assert(store.includes('getEqivaStatus(controller.signal)'),
  'the request passes its abort signal to the transport');
assert(store.includes('CACHE_MS') && store.includes('MIN_RETRY_MS'),
  'rapid callers and immediate retries use the short cache/backoff');

const components = [
  'EqivaBoltTest.svelte',
  'EqivaPairing.svelte',
  'EqivaLinkSettings.svelte',
  'ResetLockCard.svelte'
];
for (const name of components) {
  const src = read(SRC, 'lib/components', name);
  assert(!src.includes('getEqivaStatus'), `${name} still makes its own status request`);
  assert(src.includes('refreshEqivaStatus'), `${name} uses the shared status store`);
  assert(!src.includes("addEventListener('eqiva:refresh'") && !src.includes("dispatchEvent(new Event('eqiva:refresh')"),
    `${name} still fans out refresh events to sibling components`);
}

const bolt = read(SRC, 'lib/components/EqivaBoltTest.svelte');
assert(bolt.includes('document.hidden') && bolt.includes('eqivaStatusState.status?.registered'),
  'the refresh poll stops when hidden and never polls an unregistered lock');
assert(/disabled=\{[^}]*!status\?\.registered[^}]*\}[\s\S]{0,120}onclick=\{\(\) => readState\(\)\}/.test(bolt),
  'manual Refresh is disabled without a registered lock');

const hooks = read(SRC, 'routes/hooks.ts');
assert(hooks.includes('refreshEqivaStatus({ timeoutMs: 1500 })') && !hooks.includes("fetch('/eqiva/status')"),
  'the dashboard hook uses the bounded shared status request');
const eqivaHook = read(SRC, 'routes/eqiva/hooks.ts');
assert(eqivaHook.includes('refreshEqivaStatus({ timeoutMs: 1500 })'),
  'the Lock route prefetches the shared status before rendering');
const page = read(SRC, 'routes/eqiva/index.svelte');
assert(page.includes('{#if eqivaStatusState.status}'),
  'pairing/settings panels wait for a known status instead of showing duplicate errors');

const service = read(SRC, 'lib/services/eqiva.ts');
assert(/name === 'AbortError'\)\s*throw err/.test(service),
  'the service preserves intentional timeout aborts for the store');
assert(service.includes('getEqivaStatus(signal?: AbortSignal)'),
  'getEqivaStatus accepts the abort signal');
console.log(`${checks} checks, 0 failures`);
