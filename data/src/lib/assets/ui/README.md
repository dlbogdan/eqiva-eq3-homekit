# EQIVA UI SVG pack

41 original, dependency-free SVGs for the visual refresh. Open **[preview.html](preview.html)** through a local HTTP server for a light/dark contact sheet and sizing examples.

```sh
# From the repository root, then open http://localhost:4174/preview.html
python3 -m http.server 4174 --bind 127.0.0.1 --directory data/src/lib/assets/ui
```

## Contents

| Directory | Assets | Design size | Suggested display |
| --- | --- | --- | --- |
| `lock/` | 8 state illustrations | 96 × 96 | 72–96px desktop; 56–72px phone |
| `icons/` | 32 utility icons | 24 × 24 | 18–24px |
| `illustrations/` | 1 key-card illustration | 128 × 80 | 128–192px wide |

**Lock:** `locked`, `unlocked`, `moving`, `unknown`, `jammed`, `calibration`, `unpaired`, `checking`.

**Connection:** `nfc`, `bluetooth`, `bluetooth-idle`, `ethernet`, `disconnected`, `signal-0` through `signal-4`, `signal-unknown`.

**Actions and setup:** `lock`, `unlock`, `key-card`, `scan-card`, `clock`, `bell`, `sliders`, `arrow-right`, `chevron-down`, `copy`, `edit`, `pause`, `play`, `download`, `file-binary`, `check-circle`, `alert-circle`, `refresh`, `close`, `check`, `upload`.

The existing `Icon.svelte` already supplies navigation, theme, menu, search, trash, and other general icons. This pack supplies the new visual vocabulary and matching task icons. Existing-equivalent names can be migrated when their screens are refreshed; `close` corresponds to the existing `x` name.

## Rendering contract

- All assets use `currentColor`; choose color in the consuming UI. Muted/accent/warning/error are semantic decisions for the application.
- No fonts, raster images, gradients, filters, masks, embedded scripts, external references, IDs, or animation. Repeated inline instances cannot collide on IDs.
- Utility outlines use 1.8-unit round strokes on a 24-unit grid, matching the existing icon system. Signal bars are filled for legibility at small sizes.
- Lock illustrations use a 3.5-unit main outline and a very light current-color body fill. Render as illustrations rather than shrinking them to button icons.
- Closed and open shackles distinguish the two verified positions. Dashed shackles mean position is unresolved; interior glyphs distinguish checking, unknown, jammed, calibration, and unpaired. Moving uses a segmented shackle and opposing arrows.
- Keep static assets static. Any future motion belongs to the pending UI state and must respect reduced motion.
- Pack artwork is covered by the repository's license.

## Svelte integration — import only what a screen uses

Vite supports raw SVG imports without a plugin:

```svelte
<script lang="ts">
  import lockedSvg from '$lib/assets/ui/lock/locked.svg?raw';
  import unlockSvg from '$lib/assets/ui/icons/unlock.svg?raw';
</script>

<div class="lock-summary">
  <span class="lock-art">{@html lockedSvg}</span>
  <span>Locked</span>
</div>

<button type="button">
  <span class="action-icon">{@html unlockSvg}</span>
  Unlock
</button>

<style>
  .lock-art { display: inline-flex; width: 80px; height: 80px; color: var(--c-primary); }
  .action-icon { display: inline-flex; width: 20px; height: 20px; }
  .lock-art :global(svg), .action-icon :global(svg) { width: 100%; height: 100%; }
</style>
```

Use `{@html}` only for these trusted, checked-in imports. Do not inject server/user-provided SVG strings. Do not eager-glob the whole pack into the app or copy it into `public/`: ordinary unused source assets cost zero shipped bytes. These snippets are rendering examples; bind real actions and reported state in the consuming component.

For `Icon.svelte`, copy the simple path geometry where appropriate. Assets with multiple elements, fills, or opacity need those elements preserved; flattening them into the existing single stroked path loses their appearance. Keep one rendering path per use rather than shipping both a path dictionary and raw copies of the same icons.

### Theme and accessibility

SVG files default to `aria-hidden="true" focusable="false"` because the UI should supply a visible label. A labelled parent button provides the accessible name for utility actions. For a standalone meaningful image, label its wrapper (`role="img" aria-label="…"`), or change the root to a labelled image role and remove `aria-hidden`.

Inline SVG inherits CSS color. An external `<img src="…svg">` **does not inherit its parent's `currentColor`**; inline it for themed UI. Do not use a CSS mask for the lock illustrations because it removes their tint/stroke distinction.

### State semantics

| Asset | Use |
| --- | --- |
| `lock/locked` / `lock/unlocked` | Verified bolt position. Never infer physical door-open state. |
| `lock/checking` | First read pending, with `Checking…` text. |
| `lock/unknown` | No verified position or an unknown report. |
| `lock/moving` | Firmware reports `inMotion`; a queued HTTP request alone is insufficient. |
| `lock/jammed` | Explicit jammed state. Dashed shackle deliberately avoids claiming locked. |
| `lock/calibration` | Firmware reports calibration needed; pair with recovery instructions. |
| `lock/unpaired` | No registration; pair with the registration action. |
| `bluetooth-idle` | Radio idle between sessions, not a fault. |
| `disconnected` | Actual connection unavailable, with a descriptive label. |
| `signal-0` | Explicitly no signal; not a default for missing data. |
| `signal-unknown` | RSSI/readiness unavailable. |
| `signal-1…4` | Increasing strength; use the application's quality mapping and a text alternative. |

Keep the last verified lock illustration while a command is merely queued, with separate waiting text/clock. Timeout/reboot errors do not imply an unlocked or jammed bolt. Firmware `verifiedState` and wire `lastJob.lockStatus` use different numeric mappings; resolve those outside this asset pack.

The `scan-card` mark is a scan affordance, not a scannable QR. Generate the real pairing QR through the existing `PairingQR.svelte`. The key-card illustration is a generic finish preview, not an Apple Wallet screenshot. Keypad layout/pin previews remain CSS-grid UI tied to the actual keymap; no fixed diagram is included that could misrepresent wiring.

## Preview and footprint

`preview.html` fetches only these local SVG files and renders both themes, actual-size icons, lock states, and finish colors. It is a development contact sheet, not a product route. Its sample controls change only the preview. `app.css` excludes this directory from Tailwind's source scan so the contact sheet and documentation cannot generate unused application utilities; put any future Tailwind-styled components outside this asset directory.

The 41 SVG files total **13,842 bytes** of readable source, or **1,423 bytes** when concatenated and gzipped at level 9. This is a pack-compressibility measurement, not a claimed production bundle delta.

The app now consumes the pack: `UiIcon.svelte` imports only the utility icons in use, `LockArt.svelte` imports the eight lock states, and `FinishPicker.svelte` imports the key-card illustration. Unused pack files remain in the repository but are not bundled. Raw imports stay inline in the current JS bundle, creating no extra network requests.

The production build after the visual refresh is **152,594 bytes gzipped** in total, or **106,230 bytes** excluding the lazy QR chunk; CSS is **8,944 bytes**. The refresh ceilings are 153,600 total, 107,520 excluding jsQR, and 9,216 CSS. Baseline before the refresh was 148,420 total; the increase is mostly the inline SVG artwork and new state/choice controls.

For reusable development fixtures, run `bun test/web/ui_fixture.mjs --dist data/dist` from the repository root and open `http://localhost:4173/eqiva?fixture=calibration` (also `unregistered`, `pending`, `moving`, `waiting`, `jammed`, `unknown`, `never`).
