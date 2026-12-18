# Portable UI plan (HomeKey-ESP32 family)

This is the transplant brief for the redesigned Svelte web UI in `data/src`. It is
written so an agent can rebuild the same design in another HomeKey-ESP32-based
firmware project without copying EQIVA-only pages it does not need.

Canonical implementation lives in this repo at:

| Concern | File(s) |
| --- | --- |
| Tokens, reset, all primitives | `data/src/app.css` |
| Light/dark store + logo colour | `data/src/lib/stores/theme.svelte.ts` |
| App shell / mobile drawer / setup surface | `data/src/routes/layout.svelte` |
| Grouped navigation | `data/src/lib/components/NavigationMenu.svelte` |
| Icon set | `data/src/lib/components/Icon.svelte` |
| Sticky save bar | `data/src/lib/components/SaveBar.svelte` |
| Toasts | `data/src/lib/components/Notification.svelte` |
| Page patterns | `data/src/lib/components/App*.svelte`, `HKInfo.svelte`, `LogViewer.svelte`, `AppOTA.svelte` |
| Route hooks | `data/src/routes/*/hooks.ts` |
| Captive portal / setup hand-off | `data/src/routes/captive-portal/`, `SetupHandoff.svelte` |

---

## 1. Hard constraints

- **Must not grow the bundle.** Current EQIVA build: **148,479 B gzipped total**
  (`index.html.gz`, CSS, JS chunks, lazy jsQR). Before this redesign it was
  169,381 B. The classic ESP32 web partition is only 256 KB.
- **No new runtime dependencies.** No icon library, webfont, chart library, UI
  framework, or extra image assets. Use system fonts, existing logo, inline SVG.
- **Tailwind CSS 4 + Svelte 5 runes** are the implementation stack here. Do not
  import DaisyUI's plugin; the current build defines its own primitives in
  `app.css`. (`daisyui` may remain in a fork's `package.json`, unused.)
- **Keep board-safe behaviour**: every setting from the old UI must remain
  reachable, destructive confirmations/warnings must stay, and captive portal /
  setup hand-off pages must stay lightweight and free of navigation/WebSocket.
- **Mobile first**: usable at 360 px, clean at 1440 px; no horizontal page scroll.

The bundle gate is per project: measure `data/dist` gzipped bytes before and
after, and require `after <= before` (and comfortably under the target board's
filesystem size).

---

## 2. Design language

### 2.1 Tokens

Define CSS variables on `:root` and `[data-theme='dark']`; expose them to Tailwind
with `@theme inline`. Copy the exact blocks from `data/src/app.css`; the palette is:

| Token | Light | Dark | Role |
| --- | --- | --- | --- |
| `--c-base-100` | `#f4f6f9` | `#0e141b` | app background |
| `--c-base-200` / `--c-surface` | `#ffffff` | `#151d27` | cards, sidebar, inputs |
| `--c-base-300` | `#e9eef4` | `#1d2734` | alternate fills |
| `--c-surface2` | `#eff3f7` | `#1c2633` | subpanels, inactive tabs, toggles |
| `--c-line` | `#d9e1ea` | `#2a3646` | 1px borders |
| `--c-base-content` | `#17212b` | `#e7eef6` | primary text |
| `--c-muted` | `#5a6a7c` | `#94a5b8` | secondary text |
| `--c-primary` | `#0e7c87` | `#35b6c3` | accent, active states |
| `--c-primary-content` | `#ffffff` | `#042126` | text on accent |
| `--c-info` | `#0369a1` | `#5fc7f5` | info |
| `--c-success` | `#15803d` | `#57d98d` | ok/connected |
| `--c-warning` | `#b45309` | `#f4bd52` | warnings/unsaved |
| `--c-error` | `#b91c1c` | `#f47c7c` | destructive/errors |

Each semantic colour also has `-content` and `-soft` variables (`--c-info-soft`,
`--c-success-soft`, `--c-warning-soft`, `--c-error-soft`). Expose short Tailwind
names via `@theme inline`: `base-100/200/300`, `base-content`, `primary`,
`secondary`, `accent` (alias primary), `neutral`, `info`, `success`, `warning`,
`error` + their `-content` forms, `muted`, `line`, `surface`, `surface2`,
`infosoft`, `ok`, `oksoft`, `warn`, `warnsoft`, `bad`, `badsoft`. This lets
templates use `bg-surface`, `border-line`, `text-muted`, `text-ok`, `bg-badsoft`,
etc.

Typography: system UI sans (`ui-sans-serif, system-ui, ...`) at 14 px base,
1.5 line-height; mono (`ui-monospace, ...`) only for identifiers, setup codes,
topics, fingerprints, payloads, raw logs. Headings use tight tracking
(`-0.02em`).

### 2.2 Shape, density, motion

- Radius: cards 14 px, subpanels/inputs/buttons 8–11 px, pills 999 px.
- Borders are 1 px `--c-line`; avoid heavy shadows. Cards use
  `box-shadow: 0 1px 2px var(--c-shadow)`.
- Page max width 1120 px, padding `24px 20px 96px` (bottom room for sticky save
  bar). Mobile content padding is still 20 px.
- Desktop sidebar 240 px (`w-60`); breakpoint `lg` = 1024 px.
- Buttons: 36 px default, 30 px `.btn-sm`, 24 px `.btn-xs`; icon+label 6 px gap.
- Inputs/selects/textarea: 36 px min-height, 13 px text; focus ring uses primary
  at 18% opacity; disabled uses `surface2` + muted.
- Switches: 38 × 22 px pill, 16 px knob; checked uses primary.
- Transitions only for background/border/transform, 150 ms; spinners 0.8 s.
- Icons: 18 px, 1.8 stroke, round caps/joins, inline SVG from `Icon.svelte`.
  Add new names to its path map; never add an icon dependency.

### 2.3 Primitive classes (`app.css` → `@layer components`)

Templates should compose these; do not hand-roll a new card/button/input style.

- Layout: `.page`, `.page-head`, `.page-title`, `.page-sub`
- Surfaces: `.panel`, `.panel-pad`, `.panel-title`, `.panel-sub`, `.subpanel`,
  `.danger-panel`
- Forms: `.field`, `.field-label`, `.field-help`, `.input`, `.select`,
  `.textarea`, `.switch`, `.checkbox`, `.switch-row`, `.switch-row-title`,
  `.switch-row-sub`
- Buttons: `.btn` + `.btn-primary`, `.btn-ghost`, `.btn-outline`, `.btn-danger`,
  `.btn-danger-solid`, `.btn-sm`, `.btn-xs`, `.btn-square`, `.btn-block`
- Feedback: `.badge` + `-outline/success/warning/error/info/primary`,
  `.alert` + `-warning/-error/-success/-info`, `.link`
- Navigation/tabs: `.tabs`, `.tab`, `.tab-active`, `.nav-link`, `.nav-active`,
  `.nav-group-label`
- Actions/status: `.save-bar`, `.save-bar-note`, `.toast`, `.loading-spinner`
  (`-xs/-sm/-lg`), `.skeleton`
- Logs: `.level-ERROR/WARN/INFO/DEBUG/VERBOSE`,
  `.badge-level-ERROR/WARN/INFO/DEBUG/VERBOSE`

Rules for controls:

- Use `<label class="switch-row">` wrapping text + `<input class="switch">` so
  the whole row is clickable and gets an accessible name.
- Put units in labels (`Timeout (ms)`, `Port`, `Grace Period (s)`), not only
  placeholders; keep short helper text visible.
- Use `<label class="field-label" for="id">` + input `id` everywhere.
- Segmented `.tabs` for 2–4 parallel groups only; collapse/`<details>` only for
  advanced/read-only data, never for primary settings.
- Status must always carry text (not colour alone) and use `role="status"` /
  `role="alert"` where the old page did.
- Errors use the toast store or inline alerts; do not add `alert()` noise.

---

## 3. App shell and navigation

`layout.svelte`:

- Normal app: full-height flex, desktop sidebar on the left, scrollable main.
- Mobile: top bar with menu button, device name (skeleton until `systemInfo`),
  connection dot + Online/Reconnecting/Offline; slide-over drawer with overlay
  and close button. NavigationMenu closes the drawer on link click.
- Setup surface: when `route.pathname.startsWith('/captive-portal')` or
  `setupHandoff.phase !== 'idle'`, render **no navigation and no WebSocket** — a
  centered `.panel` for hand-off or the portal's own layout. Preserve this
  contract; it is required over the setup access point.
- Sidebar brand: logo in primary-tinted square, device name, live WebSocket
  status; bottom theme toggle (`Dark theme` / `Light theme`, moon/sun icon).

Navigation grouping is **domain-first**, not transport/technical:

```
Overview
DOOR          Lock, Keypad
INTEGRATIONS  Apple Home, MQTT
HARDWARE      Peripherals, Indicators & Triggers
SYSTEM        Settings, Updates, Logs
```

Derivation rules for another project:

1. Overview is always first (health/lock status summary + links).
2. Group by what the user is configuring; put Apple Home (HomeKit pairing +
   HomeKey behaviour/reader identity) together, MQTT as its sibling.
3. Never create `HARDWARE → Hardware`; the hardware page is **Peripherals**
   (NFC reader, Ethernet, board pins/radio), and event-driven LED/GPIO outputs
   are a separate **Indicators & Triggers** page.
4. Keypad gets its own page under Door; its matrix pins stay with its layout,
   debounce and code rules rather than being split into Peripherals.
5. Move destructive actions next to the thing they destroy: Reset/forget lock
   on Lock; Reset Apple Home pairing on Apple Home; Start AP / Reset WiFi on
   Settings → Network; Reboot on Settings → Maintenance. Keep explicit scope
   copy and confirmation.
6. Drop whole nav entries for features a port does not have. Do not keep empty
   pages or dead links.

Routes use `sv-router` directories with per-route `beforeLoad` hooks. Legacy
URLs can redirect inside a hook with `throw navigate('/new-path')`. Keep the
captive portal route layout separate and no-navigation.

---

## 4. Page recipes

### 4.1 Config page (the common pattern)

Use for Apple Home, Keypad, Peripherals, MQTT, Settings.

- Route `hooks.ts` sets loading state, fetches config endpoint(s) in parallel,
  stores `{ config, error }` in `route.meta.<page>Data`, handles null/error.
- Component receives nullable config + error; returns early with `.alert
  alert-error` if missing.
- Keep two snapshots:
  ```ts
  let baseline = $state(snapshot(initial));
  let config = $state(snapshot(initial));
  const dirty = $derived(
    Boolean(initial) && Object.keys(diff(snapshot(baseline), snapshot(config))).length > 0
  );
  ```
  Save sends `diff(baseline, config)`; on success assign both from response;
  Reset restores `config` from `baseline`.
- Wrap form sections in `.panel.panel-pad`; put nested groups in `.subpanel`.
- End every form with:
  ```svelte
  <SaveBar {dirty} onReset={resetForm}
    note="Saving restarts the device to apply … settings." />
  ```
  Use `submitLabel="Save changes"` and an immediate-apply note when the config
  does not reboot (e.g. hardware indicators). Disable save/reset when clean;
  show `Unsaved changes` badge when dirty.
- Fields/warnings hidden behind conditionals (Web auth on, HTTPS on, keypad
  enabled, custom MQTT states) must preserve the same conditionals and copy.
- Preset-heavy hardware pages: keep original preset effects, but render all
  subpanels in the compact card style; connected status uses dot + text.

### 4.2 Control / status page (Lock, Overview)

- Overview = compact action/status card (Lock/Unlock/Read state from a compact
  variant of the bolt-test component), HomeKey reader summary card, and system
  info rows. Link to the full detail page instead of duplicating issuers.
- Lock page grid: Bolt control + pairing/poll/persistent-link cards side by side
  on desktop (single column mobile), Reset Lock danger panel last spanning the
  width. Pairing actions are immediate (spinner in button, inline message),
  not part of a SaveBar.
- Keep board-state diagnostics inside a collapsed `<details class="subpanel">`
  and keep all safety text (calibration, persistent link battery/phone-app
  warning, credential/expiry warnings).

### 4.3 Event outputs page (old "Actions" replacement)

Organise by **event → output**, not by legacy tab names:

- NeoPixel card: pin + pixel type; three event subpanels (success/failure/tag),
  each duration + R/G/B inputs + live colour swatch.
- GPIO outputs card: HomeKey success/failure subpanels, NFC tag event group,
  collapsible advanced "second action on HomeKey success", lock-state output
  with momentary mode/timeout. Keep each field exactly once; remove duplicate
  controls from old nested collapses.
- SaveBar note: applies immediately; pin/pixel-type changes reboot.

### 4.4 Logs / OTA / Certificates

- Logs: full-height flex layout, toolbar panel with search, runtime level
  select, filter chips, backlog size, export/clear; live log panel with count,
  auto-scroll switch, clickable rows, expanded details and scroll-to-bottom.
  Preserve virtualization (`@tanstack/svelte-virtual`).
- OTA: info strip of four subpanel stats, side-by-side Firmware/Filesystem upload
  panels, conditional Upload Both, progress card, error alert, upload log.
- Certificates: status subpanel with delete buttons, expiry/CA warnings, upload
  requirements callout, three file inputs, progress bars, upload button. Keep
  file-type validation and MQTT/HTTPS mode differences.

### 4.5 Captive portal / setup hand-off

- Portal reuses `.panel`, `.tabs`, `.field`, `.input`, `.btn`, `.alert`,
  `.subpanel` (via shared HardwareConfig-style component) but stays a single
  narrow column (max-w-md).
- Keep the Wi-Fi setup path functional over the board's AP: no scripted browser
  navigation except the single deferred reload after save; `continueUrl` stays
  `/eqiva?continue=1`; explicit `target="_blank"` link; no camera/pairing flow
  on portal page.
- Hand-off component stays one short line per state with a spinner and the board
  URL; do not add headings or long copy.

---

## 5. Adapting to another HomeKey-ESP32 project

1. **Inventory the existing UI first.** List every route, tab, field, toggle,
   destructive button, status readout, and conditional warning. Build a mapping
   table: old location → domain page → subpanel/field. Verify each row is placed
   exactly once.
2. **Choose the present features.** Keep only nav groups/pages backed by that
   firmware's APIs. Typical omissions are EQIVA lock/keypad pages; keep
   Apple Home, MQTT, Peripherals, Indicators & Triggers, Settings, Updates,
   Logs that exist there.
3. **Copy foundation files.** `app.css` token/layer section, theme store,
   `Icon.svelte`, `Notification.svelte`, `SaveBar.svelte`, `layout.svelte`,
   `NavigationMenu.svelte`. Replace logo/device title strings; keep the same
   layout mechanics.
4. **Adapt services, not presentation.** Reuse existing API functions and WS
   store. If endpoints differ, write thin service wrappers and route hooks;
   keep the config page's baseline/diff/save pattern and immediate-action
   pattern (optimistic UI only where old code had it; otherwise board response
   is truth).
5. **Map each page to a recipe above.** Keep tabs/fields/warnings identical in
   meaning. Replace DaisyUI classes (`card`, `btn`, `input`, `select`, `toggle`,
   `badge`, `alert`, `collapse`, `steps`, `collapse` etc.) with the primitives
   listed in §2.3 and Tailwind layout utilities. Do not leave half-DaisyUI
   markup: remove `@plugin "daisyui"` and the old theme block from `app.css`.
6. **Delete dead code after migration** (old mega-components, unused CSS,
   duplicated markup) before measuring size.
7. **Verify before declaring done** (scope below).

---

## 6. Verification checklist

- `bun run check` passes; ideally 0 errors **and 0 warnings**.
- Production build succeeds (`bun run build`); gzipped `dist` total ≤ original
  bundle and fits the target partition.
- Existing source-level web tests still pass (`scripts/check-web-eq3.sh` or
  project equivalent), especially handoff/captive-portal and pairing-source
  assertions.
- Load every route at ~375 px and desktop width in light and dark mode against
  mock/real APIs; no uncaught console errors. Test:
  - sidebar + mobile drawer open/close, active link state, theme toggle;
  - dirty state enables Reset/Save, clean state disables them; save toast appears
    where it does not cover the save bar;
  - conditional sections toggle (Web auth, HTTPS/cert manager, keypad, MQTT
    custom states, SSL/TLS, NFC reader types, Ethernet preset fields);
  - destructive confirmations still fire and explain exact scope;
  - captive portal two tabs + hardware panel render, and setup hand-off still
    shows only spinner + address;
  - keyboard focus ring visible; every switch/input has an accessible name.
- No lock/bolt commands are sent by UI-only verification or OTA tests.

---

## 7. Anti-patterns to reject in review

- New icon/font/component libraries, external images, or CSS resets that add
  bytes.
- Re-introducing a junk-drawer "System" tab that mixes Apple Home, keypad,
  security and resets; keep domain pages.
- `HARDWARE → Hardware` naming, duplicate group/page names, dead nav items.
- Nested collapse for primary forms; duplicate "Momentary" controls; duplicate
  Reboot buttons.
- One-off inline styles for cards/buttons instead of `.panel` / `.btn`; repeated
  full Tailwind strings for patterns that already have classes.
- Native `alert()` for API errors, or toasts overlapping the sticky save bar
  (toast sits top-right: `top: 68px` mobile under header, `top: 16px` at `lg`).
- Editing chip/OTA/platform code to make a UI port work; adapt presentation
  around existing endpoints.
