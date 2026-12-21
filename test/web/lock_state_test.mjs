// Presentation mapping for lock state. Confirmed positions, pending requests, and
// movement are distinct; a requested target is never shown as a confirmed position.
// Run: scripts/check-web-eq3.sh
import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const SRC = path.join(import.meta.dirname, '..', '..', 'data', 'src');
const TS = path.join(SRC, '..', 'node_modules', 'typescript', 'lib', 'typescript.js');
const tsModule = await import(pathToFileURL(TS).href);
const ts = tsModule.default ?? tsModule;

let checks = 0;
const assert = (cond, msg) => {
  checks += 1;
  if (!cond) throw new Error(msg);
};
const src = fs.readFileSync(path.join(SRC, 'lib/utils/lockState.ts'), 'utf8');
const body = ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ESNext } })
  .outputText.replace(/^\s*import .*?;$/gm, '').replace(/^export\s+/gm, '');
const { presentLock, positionName } = new Function(`${body} return { presentLock, positionName };`)();

const base = {
  registered: true,
  credentialConfirmed: true,
  credentialSuspect: false,
  pendingPairing: false,
  calibrationNeeded: false,
  inMotion: false,
  verifiedState: 1
};

assert(presentLock(null).art === 'checking' && presentLock(null).label === 'Checking…',
  'no status is checking, not locked or unpaired');
let v = presentLock(base);
assert(v.art === 'locked' && v.label === 'Locked' && v.tone === 'accent' && !v.pending,
  'verified locked maps to the locked state');
v = presentLock({ ...base, verifiedState: 0 });
assert(v.art === 'unlocked' && v.label === 'Unlocked', 'verified unlocked maps to unlocked');
v = presentLock({ ...base, requestedTarget: 0 });
assert(v.art === 'locked' && v.pending && v.target === 'Unlocked',
  'a requested unlock keeps the last verified art and marks the wait');
v = presentLock({ ...base, verifiedState: 0, requestedTarget: 0 });
assert(!v.pending && v.target === '',
  'a target equal to the verified position is not shown as pending');
v = presentLock({ ...base, inMotion: true, requestedTarget: 0 });
assert(v.art === 'moving' && v.pending && v.target === 'Unlocked',
  'reported movement maps to moving with the requested target');
v = presentLock({ ...base, verifiedState: 2 });
assert(v.art === 'jammed' && v.tone === 'error', 'jammed is an error state');
v = presentLock({ ...base, verifiedState: 3 });
assert(v.art === 'unknown' && v.label === 'Unknown' && v.tone === 'neutral',
  'an unknown reading is neutral, not jammed or unlocked');
v = presentLock({ ...base, verifiedState: -1 });
assert(v.art === 'unknown' && v.label === 'Not verified', 'never verified is named plainly');
v = presentLock({ ...base, calibrationNeeded: true, verifiedState: 3 });
assert(v.art === 'calibration' && v.tone === 'warn', 'calibration has its own warning state');
v = presentLock({ ...base, registered: false });
assert(v.art === 'unpaired' && v.label === 'Not registered', 'unregistered is unpaired');
v = presentLock({ ...base, registered: false, pendingPairing: true });
assert(v.art === 'unpaired' && v.tone === 'warn' && v.label === 'Pairing pending',
  'a pending pairing stays distinct from unregistered');
v = presentLock({ ...base, credentialSuspect: true });
assert(v.art === 'unpaired' && v.tone === 'error' && v.label === 'Credential rejected',
  'a rejected credential is visible and actionable');
assert(positionName(99) === 'Code 99', 'unknown numeric codes are not mislabeled');

const card = fs.readFileSync(path.join(SRC, 'lib/components/EqivaBoltTest.svelte'), 'utf8');
const refreshButton = card.slice(card.indexOf('onclick={() => readState()}') - 220, card.indexOf('onclick={() => readState()}'));
assert(refreshButton.includes('disabled={busy !== \'\' || !status?.registered}'),
  'Refresh is disabled when no registered lock is reported');
console.log(`${checks} checks, 0 failures`);
