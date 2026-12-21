# Visual refresh — agent implementation plan

## Goal

Make this feel like a small, well-designed physical-device controller: visual state first, clear actions second, configuration on demand. Reduce explanatory text and repetitive boxes while keeping the shipped UI small.

**Recommended direction:** a restrained instrument-panel aesthetic, with one distinctive lock-state graphic, compact status rows, and flat settings sections. Keep the existing teal accent and system fonts; invest in composition and useful visual controls.

## Review basis

- Reviewed the current implementation at commit `f84481b3045261c5` on 2026-12-21. Previous plans and reviews were not read.
- Rendered the production UI against local, synthetic API/WebSocket responses. Visually inspected desktop Overview, Lock, Apple Home, Settings, and Indicators & Triggers, plus Lock at a 390px viewport width. Inspected other routes/components in source.
- The screenshots used representative registered/healthy data, not a live board. Exceptional states and real iOS captive-browser behavior still require implementation-stage verification.
- Current checks pass: `bun run check` reports zero errors/warnings; all seven `test/web` suites pass, totaling 157 checks; production build succeeds.
- This document specifies implementation work. The current review has not changed application code.

## 1. Diagnosis, in priority order

| Priority | Finding | Current evidence | Required change |
| --- | --- | --- | --- |
| P0 | The lock has no strong visual identity. Its main representation is a word surrounded by supporting text and small buttons. | `EqivaBoltTest.svelte:281–361` | Give actual bolt state a purposeful SVG illustration and a stronger state/action hierarchy. |
| P0 | Setup competes with everyday operation even after pairing. The paired desktop Lock page devotes an entire column to registration instructions, a textarea, confirmation checkbox, and two CTAs. | `routes/eqiva/index.svelte`, `EqivaPairing.svelte:243–368` | Make pairing state-dependent: prominent when needed; a compact registered row otherwise. |
| P0 | Nearly every title has a sentence underneath that repeats it. The effect is documentation embedded in every control. | `HKInfo`, `AppHomeKit`, `AppSystem`, `AppMqtt`, `EqivaLinkSettings` | Delete tautological introductions; reveal substantive help where it is needed. |
| P1 | Borders, filled subpanels, badges, and rounded switch boxes give almost everything equal visual weight. | `app.css` `.panel`, `.subpanel`, `.switch-row`; nested panels throughout | Use spacing and dividers for ordinary grouping. Reserve surfaces for distinct tasks and overlays. |
| P1 | Overview prioritizes troubleshooting metadata. Reader IDs, firmware hashes, heap, and ten system rows compete with lock state. | `HKInfo.svelte:49–146` | Replace this with a dominant lock surface, a small connection summary, and collapsed device details. |
| P1 | Apple Home repeats “HomeKit pairing,” displays the setup code twice, and exposes the raw `X-HM://` payload. | `AppHomeKit.svelte:96–132`, `PairingQR.svelte:55–78` | Make the QR and formatted code the focal point; editing and raw data are secondary. |
| P1 | Settings use large cards to explain very small changes. Device Name repeats its label and the MQTT stability note; authentication repeats its meaning in both section and switch copy. | `AppSystem.svelte:159–205,295–307` | Use compact label/control rows, a live hostname preview, and conditional fields. |
| P1 | Visual settings are still mostly text inputs. LED colors are three numeric channels with a tiny swatch; keypad layout is a dropdown without a preview. | `AppActions.svelte:102–188`, `AppKeypad.svelte:128–221` | Add native color controls and a small CSS-grid keypad preview using existing data. |
| P2 | Save controls occupy space when nothing changed, and a reboot note is repeated on multiple surfaces. | `SaveBar.svelte`, `AppKeypad.svelte:272–283` | Show a compact dirty-state bar only when relevant; communicate save effects once at the action. |

**Underlying problem:** too many equally weighted explanations and containers. Merely changing colors, adding icons to headings, or enlarging corner radii will not fix it.

## 2. Visual contract

All implementation agents use this contract before creating page-specific styling.

### Layout and hierarchy

- Retain the desktop sidebar and mobile drawer, including route URLs and keyboard behavior. Use a roughly 216–224px desktop sidebar, consistent icon strokes, and a quiet active marker. Keep readable navigation labels.
- Keep the main content near the existing 1120px maximum. Use approximately 24–32px desktop and 16px mobile page gutters.
- Page header: one title and relevant action/status. Remove default descriptive subtitles. Use a subtitle only when the title genuinely cannot establish context.
- Use a 4px spacing scale. Start with 24px between major sections, 16px within a group, and 8px between related controls.
- Main lock state: 36–44px desktop, 30–36px phone. Page title: 24–28px. Section title: 15–16px. Main text/controls: 14px. Supporting text: 12–13px.
- Keep phone input text at 16px to prevent iOS focus zoom. Reduce clutter through content hierarchy, not smaller text.
- One bordered surface per distinct task. Within it, use rows, whitespace, and light dividers rather than nested rounded cards. Ordinary switch rows have no individual filled box.
- Main task controls on phones have approximately 44px targets. Larger invisible hit areas or row labels can preserve compact visual controls.

### Color, shape, and graphics

- **Asset pack ready:** `data/src/lib/assets/ui/` contains lock-state illustrations, utility SVGs, and a key-card illustration. Its `README.md` documents state semantics and size-efficient integration; `preview.html` provides a light/dark contact sheet. Import only the assets a screen uses.
- Keep a neutral light/dark palette and one teal interaction accent. Use warning/error colors for actual exceptional states; routine metadata is neutral.
- Tighten the radius scale: approximately 10–12px task surfaces, 6–8px controls. Default surfaces need little or no shadow; overlays may have one.
- Extend the existing `Icon.svelte` SVG vocabulary. Add a dedicated small inline-SVG bolt/lock illustration for actual state, built from a few shapes. Do not load an icon package.
- Use a closed/open shackle or bolt-position change to distinguish locked/unlocked; pair it with a visible state label. The illustration represents **bolt state**, not whether the physical door is open.
- Keep the main graphic roughly 72–96px on desktop and 56–72px on phones. It should clarify the state without pushing actions below the fold.
- Use CSS-grid keypad previews, native color inputs, and the existing QR SVG. These visuals should communicate configuration, not decorate headings.
- Use brief 120–180ms interaction transitions and the existing reduced-motion support. Animate only actual pending work. No ornamental loops, blurred hero backgrounds, gradient dashboards, web fonts, or illustration dependencies.
- Labels and shape changes accompany color. Icon-only utility buttons require accessible names; Lock/Unlock and destructive actions retain visible labels.

### Content and disclosure

- A label names a thing; an action names a verb. Prefer “Auto-refresh,” “Bluetooth,” “Scan card,” and “Device details” over explanatory headings.
- Delete helper text that restates the label. Keep units, non-obvious constraints, error recovery, and material consequences.
- Default helper text should normally fit one short sentence. Calibration, destructive confirmations, and actionable errors may need more.
- Use native `<details>` for diagnostics, rare tuning, and reference data. Keep errors and the reason a primary action is unavailable visible outside collapsed details.
- Reveal configuration only when its feature is selected. Keep editable values intact when a section closes.
- If an invalid field is hidden in a disclosure/tab, reveal its section and focus it on attempted save. Do not let hidden required fields make submission appear broken.
- Prefer persistent labels over placeholder-only fields. Do not move essential help exclusively into hover tooltips.

## 3. Screen specifications

### A. Overview — the everyday controller

```text
Overview
┌──────────────────────────────────────┬────────────────────────┐
│                                      │ Connections            │
│  [bolt graphic]   Locked             │ Wi-Fi   ▂▄▆  Home Wi-Fi │
│                   Verified 14 s ago  │ NFC     ● Ready         │
│                                      │ MQTT    ● Connected     │
│  [ Lock ]  [ Unlock ]   ↻ Refresh    │                        │
└──────────────────────────────────────┴────────────────────────┘
  › Device details                      Apple Home →   Settings →
```

- Recompose `HKInfo.svelte` around the shared lock presentation. Roughly 2:1 desktop columns; lock surface first on phones.
- Three compact connection rows replace the large system table. Use `systemInfo` readiness flags and reported values. Show Wi-Fi signal bars with a short accessible quality label; put dBm in details. For Ethernet, use only the information actually reported—the current `eth_enabled` flag is configuration, not proof of an active link.
- Keep firmware/UI version, uptime, free heap, and raw network data under `Device details`. Retain access to all existing information.
- Move reader identifiers/issuers off the default Overview surface; their detailed home is Apple Home. Link there rather than repeating them.
- Do not invent battery percentages, history graphs, HomeKit connection status, or activity feeds: the current data does not support those reliably.
- Healthy registered state should need no explanatory paragraph. Partial data shows `Checking…`/`Unavailable`, never a false zero or invented healthy status.

### B. Lock — controls first, setup when relevant

```text
Lock
┌───────────────────────────────────────────────────────────────┐
│ [bolt graphic]  Locked                 Verified 14 s ago       │
│ [ Lock ] [ Unlock ]  ↻ Refresh                               │
│ Pending/error feedback, only when needed                      │
└───────────────────────────────────────────────────────────────┘
  ✓ Registered       …44:E2                         Manage →
  › Connection settings             Auto-refresh: 5 min
  › Diagnostics
```

- Use the same state/action component as Overview, with optional detail affordances. Do not duplicate actuation or polling logic to obtain a different layout.
- A healthy registered lock gets one compact registration row. `Manage` reveals address/user details, re-registration, and the existing Forget action. Keep forgetting distinct from registering again.
- An unregistered lock gets the pairing task first: compact step markers for `Pairing mode → Scan card → Register`, one current instruction, and the relevant action. Manual entry is a clearly labelled expandable alternative.
- Pending pairing, suspect credentials, and unsuccessful registration remain visible and actionable; do not collapse them into a healthy “Registered” summary. Resume an in-progress registration after reload as today.
- Collapse auto-refresh and persistent-link tuning into `Connection settings`. Display its current setting in the closed summary. Existing Off / 5 min / 1 h presets remain, with custom seconds available.
- Preserve immediate-apply behavior for lock settings. Make “Applies immediately” clear within the opened section instead of mixing these controls with a page-level Save action.
- Show persistent-link costs next to its toggle when that section is open, with the existing enable confirmation. Condense the two paragraphs to one clear warning covering battery drain and unavailable phone-app backup; retain a short explanation of the single Bluetooth connection.
- Main request feedback is one short outcome/progress line. Put request ID, counters, wire code, stages, and timings in diagnostics, available on both compact and full views through the details destination.
- Calibration is an exception panel with the essential sequence: one Lock, wait for completion, then one Unlock; avoid pressing again while a request is open. Technical reasons/read counts go into details. Do not automate the sequence.

**State presentation contract:**

| Reported state | Primary presentation |
| --- | --- |
| No response yet | Neutral graphic + `Checking…` |
| Registered + verified locked/unlocked | Matching graphic + `Locked` / `Unlocked`, with verification age |
| Request accepted, movement not reported | `Request sent` / `Waiting for lock`; retain last verified state |
| `inMotion` true | Moving indication + actual pending target if available |
| Jammed / unknown / never verified | Distinct warning/neutral graphic + explicit state; do not select a successful state |
| Request timeout, reboot, or error | Visible outcome; retained state is labelled as last verified |
| `linkUp` false with persistent link off | Neutral Bluetooth detail; a sleeping/disconnected radio between jobs is not a failed lock |

`verifiedState`, wire `lastJob.lockStatus`, and requested target are different vocabularies. Preserve their current mappings and request/boot correlation. HTTP acceptance is not proof that the bolt moved. “Stop waiting” stops the UI wait, not the board request, and must continue to say so.

### C. Apple Home — pairing card and visual choices

- Put the QR on the left and device name/formatted setup code on the right, stacked on mobile. Remove the inner duplicate “HomeKit Pairing” heading and the raw URI from the normal view.
- Keep a single short instruction: `Scan in Apple Home → Add Accessory.` Manual-code guidance remains available. Preserve the white QR backing and quiet zone in both themes.
- Use `Edit code` to reveal the existing eight-digit input. When editing, clearly distinguish unsaved code/QR from the applied configuration; don't suggest an unsaved QR is ready to pair.
- Replace the two mutually exclusive “Always…” switches with one labelled native-radio choice: `On tap: Toggle / Lock / Unlock`, mapped to the existing two boolean fields. Verify firmware default semantics and legacy both-true behavior before finalizing the mapping; opening the page must not silently normalize stored values.
- Show HomeKey finish as small named swatches with a selection marker and a lightweight CSS key-card preview. Keep the four existing values. The preview is illustrative, not a screenshot of Wallet.
- Move auth-precompute tuning and raw reader/issuer identifiers into specific disclosures. Leave existing battery-reporting behavior intact; it is not a source for a new lock battery gauge.
- Reset HomeKit belongs in a compact management section, retaining its current confirmation and lock-registration distinction.

### D. Settings and MQTT — flatter, shorter forms

- Retain the existing Network/Security/Maintenance and Broker/Topics/SSL-TLS tabs.
- Group related fields with dividers. Remove redundant card headings under tabs: `Broker` does not need a “Broker Configuration” intro explaining broker settings.
- Settings Network: device-name input plus an inline derived hostname, then a compact recovery row and its conditional timing fields. Put naming rules in expandable help; say once that MQTT identifiers stay stable.
- Settings Security: one label/toggle for Web login and one for HTTPS, with dependent fields below. Keep certificate controls and their immediate-apply behavior explicit.
- MQTT: show connection state once in the page header. Keep address/port and credentials prominent; place less-used client identity/LWT settings in a clearly named advanced section. Topics remain editable and labelled.
- In `SaveBar.svelte`, show the bar when dirty or saving, with `Discard` and an accurate save verb (`Save & reboot` or `Save changes`). Avoid an idle “No changes” badge and disabled action cluster.
- A dirty bar must remain reachable while scrolling; it must not obscure the last field or focused control on short phone viewports. A successful save removes it only after the applied baseline has updated; failures retain it.
- Keep factory reset, Wi-Fi reset, and reboot controls in their existing conceptual locations, using compact action rows and existing confirmations.

### E. Peripherals, Keypad, and Indicators & Triggers — useful visuals

- **Peripherals:** compact reader and transport selection first, then only the pins relevant to that choice. Use labelled signal-to-GPIO rows rather than fabricated board artwork. Respect SPI/I²C reader differences, reader-disabled state, Ethernet presets, and chip-specific constraints.
- **Keypad:** add a small CSS-grid preview for the existing 5×3/4×4 choices, with row/column labels and the selected doorbell key highlighted. Use actual firmware keymap semantics, not a guessed arrangement. Keep accessible layout selection and exact pin editing; collapse debounce/active-level tuning separately from wiring.
- **Indicators:** present each existing LED event as one row with event label, real color swatch/native color picker, and duration. Numeric RGB channels remain available in an expanded editor and round-trip the current tuple data exactly.
- **Triggers:** summarize each existing output as `Event → GPIO · level · duration`, with an edit disclosure. Preserve every existing field; this is presentation of existing rules, not a new automation engine.
- Avoid interactive pin-diagram canvases, chart libraries, custom color-picker packages, and physical-board illustrations that would need per-board assets.

### F. Updates, Logs, and first-run setup

- **Updates:** reduce device metadata to a compact version/chip line with partition details behind a disclosure. Keep Firmware and Filesystem uploads clearly distinct. Use an upload icon, selected filename/size, and the existing native progress bar. Collapse an empty Upload Log; show errors immediately. Preserve Upload Both ordering and reboot behavior.
- **Logs:** keep the information-dense log view and virtualization. Remove its explanatory subtitle and redundant “Live Logs” heading; consolidate search, level filters, pause, export, and clear into a compact toolbar that wraps deliberately on phones.
- **Captive setup:** lead with Wi-Fi name, password, scan, and `Connect & save`. Put optional AP password and Apple Home customization in a labelled disclosure. Keep Ethernet setup discoverable before connection, including Ethernet-only configuration.
- Reuse finish swatches rather than duplicating their styling. Keep one concise link to lock management in Safari and the existing successful handoff link/address.
- Preserve the real captive-browser handoff flow and camera/photo input behavior. `SetupHandoff.svelte` already uses short state-specific copy; style it consistently without adding introductory paragraphs or extra steps.

## 4. Footprint budget

Fresh production build measured during this review; sizes are actual emitted gzip files:

| Asset | Bytes |
| --- | ---: |
| Main JavaScript | 91,960 |
| CSS | 7,994 |
| HTML | 1,384 |
| Rolldown runtime chunk | 360 |
| Route-validation chunk | 358 |
| Lazy jsQR decoder | 46,364 |
| **All files** | **148,420** |
| **All files excluding lazy jsQR** | **102,056** |

- **Target:** no net increase in either total gzip bytes or the non-jsQR asset set. Try to recover space by deleting repeated markup/copy and unused styles while adding useful graphics.
- **Completion ceilings:** total shipped assets ≤150 KiB (153,600 bytes); non-jsQR assets ≤105 KiB (107,520 bytes); CSS ≤9 KiB (9,216 bytes). Report exact before/after bytes, not package install size. These small margins are ceilings, not growth targets.
- No new production dependency, downloaded font, remote image, CDN, or required external request. Keep everything usable on a local network without internet.
- Keep `jsqr` lazy and preserve the current low-request bundling strategy in `vite.config.ts`. Inspect actual initial requests; this build emits two tiny support chunks in addition to the main bundle. Do not turn every visual component into a separately fetched chunk.
- Do not add polling, WebSocket streams, or metric histories to support decorative UI. Reuse current reported data and lifecycle cleanup.
- Development fixtures/screenshots must not enter `data/dist` or the firmware web filesystem. Dependency cleanup is justified only by measured production savings; an installed but unused package is not automatically shipped weight.
- Preserve viewport efficiency too: registered Lock controls fit in the first 390×844 phone viewport; the healthy desktop Lock surface and management/settings summaries fit in one 1440×900 view.

## 5. Agent work packets and ownership

Paths below are relative to `data/src` unless stated otherwise. Each packet is independently assignable after its prerequisites. Read the current files and this plan, not earlier plans/reviews.

### A0 — Baseline and repeatable visual fixtures

**Prerequisites:** none. **Owns:** development-only fixture/capture utilities under `test/web` if needed; baseline artifacts outside the shipped UI.

1. Record current build sizes and checks. Build a lightweight local fixture for API/WebSocket states using existing tooling; keep it outside production imports.
2. Capture matched before screenshots at 1440×900 and 390×844 in both themes. Include healthy registered, unregistered, pending, calibration, disconnected, and a dirty form.
3. Record initial asset requests and visible explanatory prose for Overview, paired Lock, Apple Home, and Settings Network. Use the same fixture values, collapsed sections, and viewport for comparisons.

**Done:** another agent can reproduce the same screens without a board, with zero fixture code in the production output.

### A1 — Shared visual foundation and shell

**Prerequisites:** A0. **Owns:** `app.css`, `routes/layout.svelte`, `NavigationMenu.svelte`, `Icon.svelte`, `SaveBar.svelte`, `Tabs.svelte`, shared notification/dialog presentation, and `data/index.html` if theme bootstrap colors change.

1. Implement the visual contract: typography, spacing, flatter rows, restrained surfaces, touch targets, focus states, sidebar, mobile header.
2. Define only the small reusable primitives actually needed by multiple pages (for example, a status row and disclosure style). Publish class/prop contracts for downstream agents.
3. Implement the dirty-only SaveBar contract without breaking form submission, reset, or current immediate/reboot distinctions.
4. Update both themes together; keep early-load background/meta colors aligned with theme tokens.

**Done:** shared controls, navigation, and one representative form work in both themes and phone/desktop layouts; shell accessibility is retained. Other agents request shared-style changes from A1 rather than editing this file concurrently.

### A2 — Overview and lock state visual

**Prerequisites:** A1. **Owns:** `HKInfo.svelte`, `EqivaBoltTest.svelte`, any small lock-state presentation component/helper it introduces.

1. Build the state graphic and compact action group, then reuse them on Overview and Lock.
2. Move low-level receipts into diagnostics, keeping outcomes/errors visible and preserving request/boot/verdict logic.
3. Replace Overview metadata panels with connection rows and Device details.
4. Add focused behavioral coverage only for new state-presentation mappings; include unknown/moving/timeout rather than testing CSS strings.

**Done:** state is visually recognizable before reading supporting text; confirmed state cannot be mistaken for a requested target; compact and full views share behavior.

### A3 — Lock setup and connection management

**Prerequisites:** A1; coordinate the A2 component contract before integration. **Owns:** `routes/eqiva/index.svelte`, `EqivaPairing.svelte`, `EqivaLinkSettings.svelte`, `ResetLockCard.svelte`.

1. Reorder the page by registration state. Show healthy registration as a row and an unregistered lock as a focused pairing task.
2. Add manual-code disclosure and compact step presentation; preserve photo upload, pending recovery, replacement confirmation, and pairing-job attribution.
3. Collapse connection tuning and consolidate persistent-link copy. Move Forget into management without hiding suspect/pending registration problems.
4. Ensure state changes cannot strand the user in a hidden form or remount an active request unnecessarily.

**Done:** a paired lock no longer shows registration instructions by default; unregistered/pending/error states expose the next useful action immediately; current pairing/polling contracts still pass.

### A4 — Apple Home and setup presentation

**Prerequisites:** A1. **Owns:** `AppHomeKit.svelte`, `PairingQR.svelte`, `routes/captive-portal/index.svelte`, captive layout presentation, `SetupHandoff.svelte`, shared finish-picker presentation if introduced.

1. Compose the QR/code card and named finish swatches; move identity details into disclosure.
2. Implement tap-action choices only after verifying current boolean semantics, including legacy inconsistent values.
3. Simplify first-run fields and helper copy while preserving Ethernet access, relative API requests, and the explicit Safari handoff.

**Done:** one visible pairing-code presentation, no raw pairing URI by default, meaningful visual finish selection, and successful setup/recovery behavior remains intact.

### A5 — Settings, MQTT, and certificate forms

**Prerequisites:** A1. **Owns:** `AppSystem.svelte`, `AppMqtt.svelte`, `CertManager.svelte`.

1. Flatten groups and remove duplicated labels/help. Reduce Network to identity, recovery, and action rows.
2. Move less-used fields behind named disclosures; keep relevant connection/certificate errors visible.
3. Integrate SaveBar behavior and keep tab/disclosure field values, native validation, and dirty guards correct.

**Done:** substantially less introductory text and nested box treatment; all fields are reachable, submitted correctly, and retained across tab/disclosure changes.

### A6 — Hardware-oriented visual controls

**Prerequisites:** A1. **Owns:** `AppHardware.svelte`, `HardwareConfig.svelte`, `AppKeypad.svelte`, `AppActions.svelte`, `SpiEthernetNote.svelte` presentation.

1. Add keypad-layout visualization and labelled signal/pin rows using actual hardware semantics.
2. Add native color editing and compact event summaries with precise numeric fallback.
3. Recompose GPIO rules as editable rows; keep pin sentinels, type-specific pins, presets, RGB tuple order, and save semantics intact.
4. Coordinate `HardwareConfig` and any shared finish styling with A4 because captive setup embeds shared hardware UI.

**Done:** layout, doorbell key, and LED colors can be understood visually; edited values round-trip exactly; disabled/peripheral-free configurations remain clear.

### A7 — Updates and logs

**Prerequisites:** A1. **Owns:** `AppOTA.svelte`, `LogViewer.svelte`, related route presentation.

1. Simplify upload metadata and promote file selection/progress.
2. Consolidate the log toolbar while retaining virtualization, filtering, expansion, pause, and export.
3. Remove empty/duplicate framing without suppressing upload failures or diagnostic content.

**Done:** clear upload choice/progress and a compact usable phone log toolbar, with no changes to upload sequencing or log retention.

### A8 — Integration, visual acceptance, and size verification

**Prerequisites:** A2–A7. **Owns:** integration fixes, relevant existing test adaptations, final screenshot/size report. Coordinate edits with the original file owner.

1. Compare matched screenshots and remove remaining duplicate narration, excessive surfaces, and inconsistent spacing.
2. Run the checks below once after integration, then repeat only for subsequent changes/failures.
3. Measure gzip output and actual initial network requests. Investigate increases; trim repeated markup/styles rather than simply raising budgets.
4. Verify exceptional states, keyboard flows, short phone layouts, and the shared hardware/setup surfaces.

**Done:** all acceptance criteria below pass, with before/after screenshots and exact size deltas in the handoff.

### Execution order

```text
A0 → A1 → A2 ─┐
          A3 ─┤  A2/A3 coordinate the lock component interface
          A4 ─┤  A4/A6 coordinate shared captive hardware presentation
          A5 ─┼→ A8
          A6 ─┤
          A7 ─┘
```

After A1, page packets can run in parallel within their ownership boundaries. A1 remains the shared-style owner. Prioritize A2/A3 first: they deliver the most visible improvement. Each handoff includes changed files, screenshots, preserved behaviors, checks run, and measured bundle delta.

## 6. Acceptance and verification

### Visual outcomes

- [ ] Overview and Lock have one obvious state/action focal point. Status is recognizable from both the graphic and a short text label.
- [ ] Healthy paired Lock shows no registration form, setup steps, or persistent-link warning until the relevant management/settings section is opened.
- [ ] Default explanatory prose is reduced by at least 50% on paired Lock, Apple Home, and Settings Network versus matched fixtures. Count visible helper/instruction text, not navigation, labels, values, or conditional errors. Achieve this by deleting repetition and moving reference detail, not by shrinking fonts or clipping content.
- [ ] Default Overview shows no reader identifiers, raw firmware hash, or heap table outside Device details.
- [ ] No duplicate pairing title/code presentation; no raw `X-HM://` URI in the default view.
- [ ] Settings groups use flat rows/dividers; no routine panel → subpanel → switch-card stack.
- [ ] Phone layouts at 360px and 390px have no horizontal page scroll; controls remain reachable at 200% zoom. Verify both themes, keyboard focus, reduced motion, and long names/errors.
- [ ] Normal text meets 4.5:1 contrast; essential control outlines/state graphics meet 3:1 where required. Color is never the sole status signal.
- [ ] Size targets/ceilings and local-only asset requirements are met.

### Behavior matrix

Exercise these through fixtures; use a board for the hardware/browser-specific paths where available:

- Registered locked/unlocked, never verified, unknown, jammed, movement, delayed command, timeout, reboot mid-request, connection failure, calibration needed.
- First pairing, manual entry, QR-photo success/failure, pending registration after reload, rejected re-registration with an existing credential, and explicit replacement confirmation.
- Persistent-link enable/cancel/failure; poll presets/custom interval; no unintended command or extra polling introduced by a visual component.
- Dirty form save/discard/failure; navigation guard; hidden-field validation; values retained across tabs/disclosures; differing save/reboot and immediate-apply actions.
- NFC disabled, SPI and I²C readers, Ethernet-only setup, both keypad layouts, disabled pin sentinels, RGB numeric/picker round-trip.
- Firmware-only, filesystem-only, combined upload, upload error, and reconnecting progress display.
- Captive Wi-Fi save → explicit browser link → handoff; missing IP; network loss; camera/photo input in Safari. Chromium screenshots alone do not verify iOS captive behavior.
- Drawer focus trap/Escape/focus return, native disclosure keyboard behavior, labelled icon buttons, and clear error announcements without continuously re-announcing status ages.

### Commands

From `data/`:

```sh
bun run check
bun run build
```

From the repository root:

```sh
bash scripts/check-web-eq3.sh
git diff --check
```

Measure all files actually emitted by the production build, including small support chunks. A temporary `--outDir /tmp/opencode/eqiva-ui-after` can keep comparison output separate from normal firmware assets; use a fresh directory per measurement.

Several current host tests assert exact source text/markup, especially calibration guidance and persistent-link warnings. A deliberate copy/layout change may require narrowly updating those assertions. Preserve the behavior/consequence being tested; do not weaken or delete coverage to accommodate a screenshot. Add new tests only for meaningful logic introduced by state/choice/value mapping; visual-only spacing and copy changes are verified through rendering.

## Completion summary expected from agents

1. Matched before/after screenshots of Overview, paired/unpaired Lock, Apple Home, Settings, and the new hardware visual controls, with phone and both-theme coverage.
2. Exact gzip bytes for main JS, CSS, support chunks, lazy jsQR, and total; list initial asset request changes.
3. Check results and the exceptional states exercised, explicitly identifying any hardware/iOS checks still outstanding.
4. A short list of remaining concrete issues, if any. Completion means visibly stronger hierarchy and less default text—not simply fewer words in the source.
