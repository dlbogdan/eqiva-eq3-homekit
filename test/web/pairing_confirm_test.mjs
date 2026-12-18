// Host checks for the pairing confirmation flag (M8): re-registering an address
// that already has a stored credential requires confirm:true, and the page
// forwards the replace-confirmation checkbox with the request.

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

const svcSrc = fs.readFileSync(path.join(SRC, 'lib/services/eqiva.ts'), 'utf8');
const svc = new Function(`${transpile(svcSrc)} return { eqivaPair };`)();

async function captureBody(...args) {
  let body = '';
  globalThis.fetch = async (_url, init = {}) => {
    body = init.body ?? '';
    return { ok: true, status: 200, json: async () => ({ success: true, queued: true }) };
  };
  await svc.eqivaPair(...args);
  return body;
}

assert(await captureBody('M001A221844E2K' + '0'.repeat(32)) ===
  JSON.stringify({ card: 'M001A221844E2K' + '0'.repeat(32) }),
  'a first registration sends only the card');
assert(await captureBody('M001A221844E2K' + '0'.repeat(32), 'Alice') ===
  JSON.stringify({ card: 'M001A221844E2K' + '0'.repeat(32), name: 'Alice' }),
  'the optional name is still sent when present');
assert(await captureBody('M001A221844E2K' + '0'.repeat(32), undefined, true) ===
  JSON.stringify({ card: 'M001A221844E2K' + '0'.repeat(32), confirm: true }),
  'explicit re-registration confirmation is sent as confirm:true');
console.log('pairing confirm: confirm:true only when the page asks to re-register');

const page = fs.readFileSync(path.join(SRC, 'lib/components/EqivaPairing.svelte'), 'utf8');
assert(page.includes('eqivaPair(code.trim(), undefined, replaceConfirmed)'),
  'the page forwards the replace-confirmation checkbox to the service');
assert(page.includes('replaceConfirmed'), 'the checkbox still gates re-registration');

console.log(`${checks} checks, 0 failures`);
