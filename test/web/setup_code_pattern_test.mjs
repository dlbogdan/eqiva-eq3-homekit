// Svelte parses `{...}` inside a plain attribute value as an expression, so
// `pattern="[0-9]{8}"` compiled to `[0-9]8` and the browser rejected every real
// 8-digit setup code. Keep the pattern as an explicit string expression.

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

const files = [
  'routes/captive-portal/index.svelte',
  'lib/components/AppHomeKit.svelte'
];
for (const file of files) {
  const source = read(SRC, file);
  assert(!/pattern="[^"]*\{/.test(source),
    `${file}: pattern attribute must not contain an unescaped Svelte expression`);
  assert(source.includes("pattern={'[0-9]{8}'}"),
    `${file}: setup code pattern must compile to [0-9]{8}`);
}

// The compiled bundle must carry the real pattern too. The build output is
// generated during `bun run build`; check it when present.
const assetsDir = path.join(REPO, 'data', 'dist', 'assets');
if (fs.existsSync(assetsDir)) {
  const scripts = fs.readdirSync(assetsDir).filter((name) => name.endsWith('.js.gz'));
  let foundPattern = false;
  let foundBroken = false;
  for (const name of scripts) {
    const full = path.join(assetsDir, name);
    const bytes = fs.readFileSync(full);
    const text = (await import('node:zlib')).gunzipSync(bytes).toString('utf8');
    if (text.includes('`pattern`,`[0-9]{8}`') ||
        text.includes('pattern`,"[0-9]{8}"') ||
        text.includes('pattern`, `[0-9]{8}`') ||
        text.includes('"[0-9]{8}"')) {
      foundPattern = true;
    }
    if (text.includes('`pattern`,`[0-9]8`') || text.includes('`[0-9]8`')) {
      foundBroken = true;
    }
  }
  assert(foundPattern, 'built bundle carries the [0-9]{8} pattern');
  assert(!foundBroken, 'built bundle does not carry the broken [0-9]8 pattern');
}

console.log(`${checks} checks, 0 failures`);
