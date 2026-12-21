// HomeKey tap choice mapping. Firmware checks lockAlwaysUnlock before lockAlwaysLock,
// so a legacy config with both booleans set acts as unlock. The UI must read the same.
import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const REPO = path.join(import.meta.dirname, '..', '..');
const SRC = path.join(REPO, 'data', 'src');
const TS = path.join(SRC, '..', 'node_modules', 'typescript', 'lib', 'typescript.js');
const tsModule = await import(pathToFileURL(TS).href);
const ts = tsModule.default ?? tsModule;
const src = fs.readFileSync(path.join(SRC, 'lib/utils/homekitTap.ts'), 'utf8');
const body = ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ESNext } })
  .outputText.replace(/^\s*import .*?;$/gm, '').replace(/^export\s+/gm, '');
const { tapActionFromConfig, applyTapAction } = new Function(
  `${body} return { tapActionFromConfig, applyTapAction };`
)();

let checks = 0;
const assert = (cond, msg) => {
  checks += 1;
  if (!cond) throw new Error(msg);
};

assert(tapActionFromConfig({ lockAlwaysLock: false, lockAlwaysUnlock: false }) === 'toggle',
  'both flags off means toggle');
assert(tapActionFromConfig({ lockAlwaysLock: true, lockAlwaysUnlock: false }) === 'lock',
  'lock flag maps to Lock');
assert(tapActionFromConfig({ lockAlwaysLock: false, lockAlwaysUnlock: true }) === 'unlock',
  'unlock flag maps to Unlock');
assert(tapActionFromConfig({ lockAlwaysLock: true, lockAlwaysUnlock: true }) === 'unlock',
  'legacy both-true config reads as unlock, matching firmware precedence');
assert(JSON.stringify(applyTapAction('toggle')) === JSON.stringify({ lockAlwaysLock: false, lockAlwaysUnlock: false }),
  'toggle clears both flags');
assert(JSON.stringify(applyTapAction('lock')) === JSON.stringify({ lockAlwaysLock: true, lockAlwaysUnlock: false }),
  'Lock sets only lock flag');
assert(JSON.stringify(applyTapAction('unlock')) === JSON.stringify({ lockAlwaysLock: false, lockAlwaysUnlock: true }),
  'Unlock sets only unlock flag');

const firmware = fs.readFileSync(path.join(REPO, 'main/LockManager.cpp'), 'utf8');
assert(firmware.indexOf('miscConfig.lockAlwaysUnlock') > 0 &&
  firmware.indexOf('miscConfig.lockAlwaysUnlock') < firmware.indexOf('miscConfig.lockAlwaysLock'),
  'firmware still gives unlock precedence when both flags are set');
const page = fs.readFileSync(path.join(SRC, 'lib/components/AppHomeKit.svelte'), 'utf8');
assert(page.includes('tapActionFromConfig(config)') && page.includes('chooseTapAction'),
  'Apple Home renders the effective tap choice and updates both flags');
assert(!page.includes('Always Lock on HomeKey') && !page.includes('Always Unlock on HomeKey'),
  'the two conflicting switches are replaced by one choice');
console.log(`${checks} checks, 0 failures`);
