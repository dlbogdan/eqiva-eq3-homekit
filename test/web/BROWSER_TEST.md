# Proper-browser UI tests

Use the in-app browser tool (Chromium), not curl, for these. The local harness uses the
same app build and a read-only fixture, with `Cache-Control: no-store` so every iframe is
a genuine cold-cache load.

## Automated fixture suite

From the repository root:

```sh
(cd data && bun run build)
bun test/web/ui_fixture.mjs --dist data/dist --port 4182
```

Open **`http://localhost:4182/__browser_test.html`** in the browser tool and wait until
`window.__TEST_DONE__` is true. All four cases must pass:

1. **Cold unregistered Lock**
   - `Not registered` appears without an intermediate `Checking…` card.
   - `Refresh`, `Lock`, and `Unlock` are disabled.
   - One app JS request, one tiny runtime request, **zero CSS requests** (styles are
     bundled into the JS; the HTML document stays small), and exactly **one**
     `/eqiva/status` request.
   - After 6 s idle, still one status request.
2. **Registered Lock**
   - `Locked` appears, `Refresh` is enabled.
   - Exactly one poll request after 5 s, with no overlapping status requests.
3. **Slow status endpoint**
   - The single request is aborted by the 4 s timeout; the page shows
     `Board unavailable` with a `Retry` button.
   - Idle requests do not pile up.
   - Clearing the delay and pressing Retry recovers to `Not registered`, making one
     additional request.
4. **Stalled first app JS**
   - The fixture stalls the first main-JS response for 12 s.
   - The startup watchdog triggers a reload after 8 s; the next load succeeds and
     reaches `Not registered`; `loadRetry` is cleared.

The harness also exposes its checks at `window.__TEST_RESULTS__` for an agent to read.
Test-only controls live under `/__test/*` in `ui_fixture.mjs`; they never change fixture
data and are not part of the shipped app.

## Real-board smoke test (browser tool)

1. Open a new browser tab at `http://10.9.30.90/`.
2. Call `reload({ tabID, ignoreCache: true })`.
3. Assert the tab has **no `loadError`** (especially not
   `ERR_INCOMPLETE_CHUNKED_ENCODING`) and reaches **`Not registered`** within 30 s.
4. In the page evaluate:
   ```js
   const nav = performance.getEntriesByType('navigation')[0];
   const resources = performance.getEntriesByType('resource')
     .map(e => ({ path: new URL(e.name).pathname, transfer: e.transferSize, ms: e.duration }));
   ({ url: location.href, heading: document.querySelector('[aria-label="Lock control"] h2')?.textContent.trim(),
      startup: !!document.querySelector('#startup'), nav: { ms: nav?.duration, transfer: nav?.transferSize },
      resources });
   ```
   Expected: no `.css` resource; exactly one `/eqiva/status` (and no more after 15 s idle
   while unregistered); main JS is the only large download.
5. Record the board's own result, not just the local fixture: an incomplete HTML response
   or no response for a minute is a **board HTTP/radio failure**, not a passing cold-load
   test. Capture `loadError`, `performance` entries, and the startup text.

A stalled module fetch does not always fire `error`; that is why `index.html` now has an
8 s first-attempt watchdog (12 s on later attempts) in addition to the script error
listener. If the document response itself is truncated, no page script can recover; that
must be fixed at the board/HTTP/Wi-Fi layer.
