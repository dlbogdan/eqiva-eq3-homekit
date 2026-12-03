#!/usr/bin/env bash
# Host checks for the front end: the counterpart to the C++ host suite in test/host.
#
#   check-web-eq3.sh              every suite in test/web
#
# These need no board and no browser. Each suite loads the files that ship under
# data/src and runs their logic (see the header of each suite for what it can and
# cannot decide), so it belongs before a bench session, not during one: it never
# touches the board, the network or the flash.
#
# `bun run check` in data/ type-checks; this is the part that checks behaviour.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
command -v bun >/dev/null 2>&1 || {
  echo "missing dependency: bun" >&2
  exit 1
}

for suite in "$here"/../test/web/*_test.mjs; do
  echo "== $(basename "$suite")"
  # Absolute path: each suite finds its inputs relative to its own location, so the
  # caller's directory never matters.
  bun "$suite"
done
