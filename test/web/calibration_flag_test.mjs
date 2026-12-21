// Host checks for the calibration flag: the board's name for "this lock cannot tell
// where its bolt is", which is what a lock does after its cells come out until the
// bolt has travelled both directions (BENCH 40). The point of these checks is the
// join - that the page, the front-end type and the firmware all name the same three
// fields and the same two reasons - because a flag that only exists in one of them is
// the same as no flag at all.
//
// Run it: scripts/check-web-eq3.sh          (or: bun test/web/calibration_flag_test.mjs)

import fs from 'node:fs';
import path from 'node:path';

const REPO = path.join(import.meta.dirname, '..', '..');
const SRC = path.join(REPO, 'data', 'src');

let checks = 0;
const assert = (cond, msg) => {
  checks += 1;
  if (!cond) throw new Error(msg);
};
const read = (...parts) => fs.readFileSync(path.join(...parts), 'utf8');

const card = read(SRC, 'lib', 'components', 'EqivaBoltTest.svelte');
const lockState = read(SRC, 'lib', 'utils', 'lockState.ts');
const types = read(SRC, 'lib', 'services', 'eqiva.ts');
const status = read(REPO, 'main', 'WebServerManager.cpp');
const rule = read(REPO, 'main', 'include', 'EqivaCalibration.hpp');

// ------------------------------------------------------- one name, three places
const fields = ['calibrationNeeded', 'calibrationReason', 'calibrationUnknownReads'];
for (const field of fields) {
  assert(types.includes(`${field}?:`), `the EqivaStatus type does not declare ${field}`);
  assert(status.includes(`"${field}"`), `/eqiva/status does not serve ${field}`);
  assert(card.includes(`status?.${field}`), `the bolt card never reads ${field}`);
}

// The reasons are tokens, and they are the same tokens on both sides. A renamed token
// would leave the card silently saying nothing about why the flag is up.
for (const token of ['position-lost', 'unknown-reads', 'none']) {
  assert(rule.includes(`"${token}"`), `the firmware no longer names the reason ${token}`);
  assert(card.includes(`'${token}'`), `the bolt card does not handle the reason ${token}`);
}

// ---------------------------------------------------------------- the card shows it
assert(/status\?\.calibrationNeeded/.test(card), 'the bolt card never branches on the flag');
assert(lockState.includes("art: 'calibration'") && lockState.includes("label: 'Calibration needed'"),
  'the lock presentation does not map the flag to the dedicated calibration state');
assert(/alert-warning/.test(card),
  'the bolt card has no warning treatment for the flag');
assert(/status\?\.calibrationNeeded[\s\S]{0,180}role="alert"/.test(card),
  'the calibration warning is not announced to assistive technology');
assert(/<strong>both directions<\/strong>/.test(card),
  'the card does not say the bolt has to travel both directions');
// ...and says what to do about it, in the order that works: one Lock, let it finish,
// then one Unlock, pressing nothing while a request is still open. That sequence is
// the difference between a lock that re-homes and eight COMMANDs in one morning.
assert(/one Lock[\s\S]{0,400}one Unlock/.test(card), 'the card does not name the sequence to run');
assert(/Do not\s+press again while a request is\s+still open/i.test(card),
  'the card does not warn against pressing again mid-request');

// The flag must not lock the buttons: running the pair is how the lock is brought
// back, so a card that disabled Lock/Unlock while the flag was up would forbid the
// only thing that clears it.
const disabled = card.match(/disabled=\{[^}]*\}/g) ?? [];
assert(disabled.length >= 2, 'the bolt card has no Lock and Unlock buttons to check');
assert(!disabled.some((d) => /calibration/i.test(d)),
  'the flag disables a button - and running the pair is what clears the flag');

// --------------------------------------------------------- the rule the flag hangs off
// The firmware refuses to raise it from a session that wrote a COMMAND: that is the
// ordinary answer from a lock that was just asked to move, and the morning this exists
// for produced eight such answers in a row.
assert(/commandSent \? current\.unknownReads/.test(rule),
  'a COMMAND no longer leaves the read count alone');
assert(/facts\.commandSent\)\s*\{\s*return Calibration\{\.needed = current\.needed/.test(rule),
  'a command-free read is no longer required to raise the flag');

console.log(`${checks} checks, 0 failures`);
