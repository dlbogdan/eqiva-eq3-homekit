<script lang="ts">
	import { saveConfig } from '$lib/services/api';
	import type { MiscConfig } from '$lib/types/api';
	import { diff } from '$lib/utils/objDiff';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { setPageDirty } from '$lib/stores/dirtyGuard.svelte';
	import RouteError from './RouteError.svelte';
	import SaveBar from './SaveBar.svelte';

	let {
		misc = null,
		error = null
	}: { misc?: MiscConfig | null; error?: string | null } = $props();

	// svelte-ignore state_referenced_locally
	let baseline = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));
	// svelte-ignore state_referenced_locally
	let config = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));

	// svelte-ignore state_referenced_locally
	let rowPinsText = $state((config.keypadRowPins ?? [39, 40, 41, 42, 45]).join(', '));
	// svelte-ignore state_referenced_locally
	let colPinsText = $state((config.keypadColumnPins ?? [46, 47, 48, 255]).join(', '));
	let rowPinsError = $state('');
	let colPinsError = $state('');
	let wiringOpen = $state(false);

	const dirty = $derived(
		Boolean(misc) &&
			Object.keys(diff($state.snapshot(baseline), $state.snapshot(config))).length > 0
	);

	// Mirrors KeypadManager: 5x3 has a dedicated '&' doorbell row; 4x4 places the
	// doorbell on A-D, defaulting to A and removable by disabling the doorbell key.
	const keypadPreview = $derived.by(() => {
		const is4x4 = config.keypadLayout === 1;
		const rows = is4x4
			? [
					['1', '2', '3', 'A'],
					['4', '5', '6', 'B'],
					['7', '8', '9', 'C'],
					['*', '0', '#', 'D']
				]
			: [
					['1', '2', '3'],
					['4', '5', '6'],
					['7', '8', '9'],
					['*', '0', '#'],
					['', '&', '']
				];
		const raw = Number(config.keypadDoorbellKey ?? 0);
		const doorbell = is4x4
			? raw === 0
				? 'A'
				: raw >= 65 && raw <= 68
					? String.fromCharCode(raw)
					: ''
			: raw === 255
				? ''
				: '&';
		return {
			is4x4,
			columns: is4x4 ? 4 : 3,
			rows: rows.map((row) =>
				row.map((label) => ({ label, doorbell: label !== '' && label === doorbell }))
			)
		};
	});

	$effect(() => {
		setPageDirty(dirty);
		return () => setPageDirty(false);
	});

	function parsePins(text: string, count: number, unusedAllowed: boolean): number[] | null {
		const pins = text.split(',').map((v) => parseInt(v.trim(), 10));
		if (pins.length !== count || pins.some((p) => isNaN(p) || p < 0 || p > 255)) return null;
		if (!unusedAllowed && pins.some((p) => p === 255)) return null;
		return pins;
	}

	function updateRowPins(value: string) {
		rowPinsText = value;
		const pins = parsePins(value, 5, false);
		if (pins) {
			config.keypadRowPins = [pins[0], pins[1], pins[2], pins[3], pins[4]];
			rowPinsError = '';
		} else {
			rowPinsError = 'Enter exactly 5 comma-separated pins (0–254).';
		}
	}

	function updateColPins(value: string) {
		colPinsText = value;
		const pins = parsePins(value, 4, true);
		if (pins) {
			config.keypadColumnPins = [pins[0], pins[1], pins[2], pins[3]];
			colPinsError = '';
		} else {
			colPinsError = 'Enter exactly 4 comma-separated pins (0–255, 255 = unused).';
		}
	}

	function changeLayout(layout: number) {
		config.keypadLayout = layout;
		// 'A'-'D' exist only on 4x4; fall back to the layout default.
		if (layout === 0 && (config.keypadDoorbellKey ?? 0) >= 65) {
			config.keypadDoorbellKey = 0;
		}
	}

	function syncPinText() {
		rowPinsText = (config.keypadRowPins ?? [39, 40, 41, 42, 45]).join(', ');
		colPinsText = (config.keypadColumnPins ?? [46, 47, 48, 255]).join(', ');
		rowPinsError = '';
		colPinsError = '';
	}

	async function saveConfigForm(e: Event) {
		e.preventDefault();
		if (!misc) return;
		if (rowPinsError || colPinsError) {
			wiringOpen = true;
			return;
		}
		const payload = diff($state.snapshot(baseline), $state.snapshot(config));
		if (Object.keys(payload).length === 0) return;
		try {
			const result = await saveConfig('misc', payload);
			if (result.success) {
				baseline = $state.snapshot(result.data);
				config = $state.snapshot(result.data);
				syncPinText();
			}
		} catch (e) {
			notifications.addError(e instanceof Error ? e.message : String(e));
		}
	}

	function resetForm() {
		config = $state.snapshot(baseline);
		syncPinText();
	}
</script>

<div class="page">
	<div class="page-head">
		<h1 class="page-title">Keypad</h1>
	</div>

	{#if !misc && error}
		<RouteError {error} />
	{:else if misc}
		<form onsubmit={saveConfigForm} class="space-y-4">
			<section class="panel panel-pad space-y-4">
				<label class="switch-row !border-0 !pt-0">
					<div>
						<p class="switch-row-title">Enable keypad</p>
						<p class="switch-row-sub">Adds HomeKit access codes and scans the keypad matrix.</p>
					</div>
					<input type="checkbox" class="switch" bind:checked={config.keypadEnabled} />
				</label>

				{#if config.keypadEnabled}
					<div class="grid gap-5 border-t border-line pt-4 md:grid-cols-[minmax(0,230px)_minmax(0,1fr)] md:items-start">
						<div class="mx-auto w-full max-w-[230px]">
							<div class="keypad-preview" style="--cols: {keypadPreview.columns}">
								<div class="key-row key-head">
									<span></span>
									{#each Array(keypadPreview.columns) as _, i}
										<span>C{i + 1}</span>
									{/each}
								</div>
								{#each keypadPreview.rows as row, r}
									<div class="key-row">
										<span class="axis">R{r + 1}</span>
										{#each row as key}
											<span
												class="key {key.doorbell ? 'is-doorbell' : ''} {key.label ? '' : 'is-blank'}"
												title={key.doorbell ? 'Doorbell key' : undefined}
											>
												{key.label === '&' ? '&' : key.label === '#' ? '#' : key.label === '*' ? '*' : key.label}
											</span>
										{/each}
									</div>
								{/each}
							</div>
						</div>

						<div class="grid gap-4 sm:grid-cols-2">
							<div class="field">
								<label class="field-label" for="keypad-layout">Layout</label>
								<select
									id="keypad-layout"
									value={config.keypadLayout}
									onchange={(e) => changeLayout(Number(e.currentTarget.value))}
									class="select"
								>
									<option value={0}>5 × 3 + doorbell</option>
									<option value={1}>4 × 4 (A–D)</option>
								</select>
							</div>
							<div class="field">
								<label class="field-label" for="keypad-doorbell">Doorbell key</label>
								<select id="keypad-doorbell" bind:value={config.keypadDoorbellKey} class="select">
									{#if config.keypadLayout === 1}
										<option value={0}>Default (A)</option>
										<option value={65}>A</option>
										<option value={66}>B</option>
										<option value={67}>C</option>
										<option value={68}>D</option>
									{:else}
										<option value={0}>Default (&amp;)</option>
									{/if}
									<option value={255}>Disabled</option>
								</select>
							</div>
						</div>
					</div>

					<details class="disclosure" open={false}>
						<summary>Access-code rules</summary>
						<div class="disclosure-body grid gap-4 sm:grid-cols-3">
							<div class="field">
								<label class="field-label" for="keypad-min">Min length</label>
								<input
									id="keypad-min"
									type="number"
									min="1"
									max="16"
									bind:value={config.keypadMinCodeLength}
									onchange={() => {
										const min = config.keypadMinCodeLength ?? 4;
										const max = config.keypadMaxCodeLength ?? 16;
										if (min > max) config.keypadMaxCodeLength = min;
									}}
									class="input"
								/>
							</div>
							<div class="field">
								<label class="field-label" for="keypad-max">Max length</label>
								<input
									id="keypad-max"
									type="number"
									min="1"
									max="16"
									bind:value={config.keypadMaxCodeLength}
									onchange={() => {
										const min = config.keypadMinCodeLength ?? 4;
										const max = config.keypadMaxCodeLength ?? 16;
										if (max < min) config.keypadMinCodeLength = max;
									}}
									class="input"
								/>
							</div>
							<div class="field">
								<label class="field-label" for="keypad-count">Max stored codes</label>
								<input
									id="keypad-count"
									type="number"
									min="1"
									max="255"
									bind:value={config.keypadMaxCodes}
									class="input"
								/>
							</div>
						</div>
					</details>

					<details class="disclosure" bind:open={wiringOpen}>
						<summary>Matrix wiring</summary>
						<div class="disclosure-body grid gap-4 md:grid-cols-2">
							<div class="field">
								<label class="field-label" for="keypad-rows">Row GPIO pins</label>
								<input
									id="keypad-rows"
									type="text"
									value={rowPinsText}
									oninput={(e) => updateRowPins(e.currentTarget.value)}
									placeholder="39, 40, 41, 42, 45"
									class="input font-mono"
									aria-invalid={rowPinsError ? 'true' : undefined}
									aria-describedby={rowPinsError ? 'keypad-rows-error' : 'keypad-rows-help'}
									autocomplete="off"
									spellcheck="false"
								/>
								{#if rowPinsError}
									<span id="keypad-rows-error" class="field-help text-bad" role="alert">{rowPinsError}</span>
								{:else}
									<span id="keypad-rows-help" class="field-help">Five comma-separated pins (0–254).</span>
								{/if}
							</div>
							<div class="field">
								<label class="field-label" for="keypad-cols">Column GPIO pins</label>
								<input
									id="keypad-cols"
									type="text"
									value={colPinsText}
									oninput={(e) => updateColPins(e.currentTarget.value)}
									placeholder="46, 47, 48, 255"
									class="input font-mono"
									aria-invalid={colPinsError ? 'true' : undefined}
									aria-describedby={colPinsError ? 'keypad-cols-error' : 'keypad-cols-help'}
									autocomplete="off"
									spellcheck="false"
								/>
								{#if colPinsError}
									<span id="keypad-cols-error" class="field-help text-bad" role="alert">{colPinsError}</span>
								{:else}
									<span id="keypad-cols-help" class="field-help">Four comma-separated pins (255 for unused).</span>
								{/if}
							</div>
						</div>
					</details>

					<details class="disclosure">
						<summary>Input tuning</summary>
						<div class="disclosure-body grid gap-4 sm:grid-cols-2">
							<div class="field">
								<label class="field-label" for="keypad-level">Input active level</label>
								<select id="keypad-level" bind:value={config.keypadActiveLevel} class="select">
									<option value={0}>Active low</option>
									<option value={1}>Active high</option>
								</select>
							</div>
							<div class="field">
								<label class="field-label" for="keypad-debounce">Debounce ticks</label>
								<input
									id="keypad-debounce"
									type="number"
									min="1"
									max="255"
									bind:value={config.keypadDebounceTicks}
									class="input"
								/>
								<span class="field-help">Scan ticks ignored after a key transition.</span>
							</div>
						</div>
					</details>
				{/if}
			</section>

			<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply keypad settings." />
		</form>
	{/if}
</div>

<style>
	.keypad-preview {
		display: grid;
		gap: 6px;
		padding: 12px;
		border: 1px solid var(--c-line);
		border-radius: 10px;
		background: var(--c-surface2);
	}

	.key-row {
		display: grid;
		grid-template-columns: 16px repeat(var(--cols), minmax(0, 1fr));
		gap: 6px;
		align-items: center;
	}

	.key-head {
		font-size: 10px;
		color: var(--c-muted);
		text-align: center;
	}

	.axis {
		font-size: 9px;
		font-weight: 600;
		color: var(--c-muted);
	}

	.key {
		display: flex;
		align-items: center;
		justify-content: center;
		aspect-ratio: 1;
		border: 1px solid var(--c-line);
		border-radius: 7px;
		background: var(--c-surface);
		font-family: var(--font-mono);
		font-size: 13px;
		font-weight: 600;
	}

	.key.is-doorbell {
		border-color: var(--c-primary);
		background: color-mix(in srgb, var(--c-primary) 14%, var(--c-surface));
		color: var(--c-primary);
	}

	.key.is-blank {
		border-color: transparent;
		background: transparent;
	}
</style>
