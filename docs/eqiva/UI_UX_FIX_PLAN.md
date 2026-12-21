# UI/UX review fix plan and status

Follow-up to the UI/UX review of the Svelte web UI (`data/src`). Scope: first-party
front-end code only (`data/src`, `data/index.html`, and the web source checks in
`test/web` where markup moved). No new runtime dependencies; bundle size stays at or
below the 148,479 B gzipped baseline.

## Verification result

- `bun run check`: 0 errors, 0 warnings.
- `scripts/check-web-eq3.sh`: 125 checks, 0 failures (calibration 25, hand-off 39,
  pairing 5, persistent link 22, poll interval 34). `persistent_link_test.mjs` and
  `poll_interval_test.mjs` now read `EqivaLinkSettings.svelte` where those controls
  moved; their assertions are unchanged.
- `bun run build`: **148,473 B gzipped total** (baseline 148,479 B; −6 B net). The
  `qrcode-generator` dependency was replaced by a fixed Version 1-M encoder in
  `data/src/lib/utils/qr.ts` (21×21, alphanumeric mode, mask 0, single RS block);
  200 random HomeKit payloads were decoded back with jsQR.
- Browser verification against the mock HTTP/WS board at desktop and 390 px mobile,
  light and dark: all routes load without app console errors or horizontal overflow;
  screenshots reviewed for Overview, Lock, Apple Home, MQTT, Peripherals, Triggers,
  Keypad, Settings, Updates, Logs, captive portal, mobile SaveBar and mobile log rows.

## Workstream 1 — Safety and destructive actions

- [x] **U1 — Unsaved-changes protection**
  - Settings keeps SaveBar and the dirty badge visible across tabs; Reboot warns when
    dirty (`AppSystem.svelte`).
  - Global dirty guard via `dirtyGuard.svelte.ts` + `blockNavigation` in
    `layout.svelte`: confirms before internal navigation, reload/tab close; wired into
    HomeKit, Keypad, Peripherals, Triggers, MQTT and Settings.
- [x] **U2 — Accessible confirmation dialog**
  - `confirm.svelte.ts` + native `<dialog>` `ConfirmDialog.svelte` (modal focus trap,
    Escape/cancel, backdrop click, focus restore) replacing all native `confirm()`
    calls (Settings, HomeKit reset, Certificates, OTA, Logs clear, persistent link,
    forget lock).
- [x] **U3 — OTA upload confirmation and inline validation**
  - Confirm dialogs before firmware/filesystem/both uploads; inline file errors with
    `aria-invalid`/`role="alert"`; progress step uses the active upload type; version
    falls back to `systemInfo.version`.
- [x] **U4 — Route error retry**
  - `RouteError.svelte` with accessible alert + Retry used by all config pages,
    Overview and reader identity.

## Workstream 2 — Accessibility

- [x] **U5 — Accessible tabs**
  - Shared `Tabs.svelte` with roving tabindex, Arrow/Home/End keys, `aria-controls`
    and `role="tabpanel"` panels used by Settings, MQTT and captive portal.
- [x] **U6 — Focus ring contrast**
  - Inputs/selects/textareas keep a visible 2 px primary outline + ring on
    `:focus-visible`; verified in screenshots.
- [x] **U7 — HomeKey colour selection semantics**
  - Group label + `aria-pressed` on Tan/Gold/Silver/Black on Apple Home and captive
    portal.
- [x] **U8 — Mobile drawer accessibility and skip link**
  - Focus enters drawer, Tab trap, Escape closes and restores focus, dialog semantics,
    `main` inert; skip-to-content link added.
- [x] **U9 — Heading hierarchy**
  - Fixed Lock, Keypad, Peripherals and captive portal headings.
- [x] **U10 — Mobile legibility, touch targets, motion and input hints**
  - Larger mobile touch targets (buttons, tabs, chips, menu 36 px), 16 px inputs on
    phones, 12 px minimum helper/label text, reduced-motion handling, input
    autocapitalize/spellcheck/inputmode hints and password show/hide toggles
    (`PasswordInput.svelte`).
- [x] **U11 — Live-region and alert consistency**
  - Missing `role="alert"` added; Notification live regions de-duplicated; error and
    warning toasts stay longer / scale with message length.

## Workstream 3 — Status and data truth

- [x] **U12 — Overview formatting and links**
  - Uptime/heap/RSSI formatted with units and quality; Settings link; reader IDs laid
    out full-width.
- [x] **U13 — Logs timestamps and layout**
  - Device timestamps drive relative/absolute times; expanded labels fixed
    (device time, uptime); page aligned to 1120 px; scroll button anchored to panel;
    Clear confirms and Export/Clear disable when empty; mobile rows show full message
    on a second line.
- [x] **U14 — Loading states instead of premature negative status**
  - `systemInfo` readiness flags gate uptime/heap/RSSI/NFC/MQTT; header/sidebar show
    Connecting; MQTT "Checking connection…" reachable; bolt card shows "checking…" and
    "Checking link…" until first status.
- [x] **U15 — Logs control feedback**
  - Log level and backlog changes report success or WebSocket-disconnected errors.

## Workstream 4 — Lock / EQIVA UX

- [x] **U16 — Balanced Lock page layout**
  - Poll/persistent cards extracted to `EqivaLinkSettings.svelte` under Bolt control in
    the left column; shared status refresh through `eqiva:refresh` events; web source
    checks updated for the new file.
- [x] **U17 — Bolt control hierarchy, diagnostics and progress**
  - Context-aware primary action (Unlock when locked, Lock when unlocked), outlined
    Read state with icon, waiting status with Stop waiting, debug details collapsed.
- [x] **U18 — Poll interval and persistent link polish**
  - Active preset indication, wider helper layout, switch-row styling, single warning
    + custom confirm, diagnostic line collapsed, message tones (info/success/error).

## Workstream 5 — Components, copy and polish

- [x] **U19 — Certificate manager**
  - Distinct Delete labels, per-button busy state, HTTPS certificate/key pairing
    validation, status loading state, alert roles and trimmed requirements copy.
- [x] **U20 — MQTT SSL and Settings copy**
  - Warning-styled hostname-verification option with plain copy; Wi-Fi recovery
    wording; OTA password helper; immediate cert upload note; Wi-Fi spelling.
- [x] **U21 — Keypad validation and layout change**
  - Doorbell Key resets to layout default on incompatible layout change; inline pin
    validation with `aria-invalid`; debounce helper.
- [x] **U22 — Peripherals preset effects**
  - Presets apply only on user change (effects removed in Peripherals and captive
    portal); headings and strapping warning calmed; NFC status loading state.
- [x] **U23 — Setup code consistency and captive portal polish**
  - Identical 8-digit hints/patterns, numeric inputmode; primary Continue in Safari
    button; network-list copy and icon; unused imports removed from captive portal.
- [x] **U24 — Copy and terminology pass**
  - Wi-Fi spelling, Forget lock terminology, setup AP password helper, filler subtitle
    cleanup, mutually exclusive HomeKey Always Lock/Unlock, NeoPixel hex readout.
- [x] **U25 — Theme/startup polish**
  - Pre-paint theme bootstrap in `index.html`, theme-color meta updates, styled startup
    state, per-route document titles, favicon request handled, header/sidebar fallback
    while connecting, logo reuses existing asset instead of a duplicate SVG string.
