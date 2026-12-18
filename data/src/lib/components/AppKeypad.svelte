<script lang="ts">
	import { saveConfig } from '$lib/services/api';
	import type { MiscConfig } from '$lib/types/api';
	import { diff } from '$lib/utils/objDiff';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import SaveBar from './SaveBar.svelte';

	let {
		misc = null,
		error = null
	}: { misc?: MiscConfig | null; error?: string | null } = $props();

	// svelte-ignore state_referenced_locally
	let baseline = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));
	// svelte-ignore state_referenced_locally
	let config = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));

	const dirty = $derived(
		Boolean(misc) &&
			Object.keys(diff($state.snapshot(baseline), $state.snapshot(config))).length > 0
	);

	async function saveConfigForm(e: Event) {
		e.preventDefault();
		if (!misc) return;
		const payload = diff($state.snapshot(baseline), $state.snapshot(config));
		if (Object.keys(payload).length === 0) return;
		try {
			const result = await saveConfig('misc', payload);
			if (result.success) {
				baseline = $state.snapshot(result.data);
				config = $state.snapshot(result.data);
			}
		} catch (e) {
			notifications.addError(e instanceof Error ? e.message : String(e));
		}
	}

	function resetForm() {
		config = $state.snapshot(baseline);
	}
</script>

<div class="page">
	<div class="page-head">
		<div>
			<h1 class="page-title">Keypad</h1>
			<p class="page-sub">Matrix keypad wiring and access-code rules. Access codes are managed from the Home app.</p>
		</div>
	</div>

	{#if !misc && error}
		<div class="alert alert-error"><span>Error: {error}</span></div>
	{:else if misc}
		<form onsubmit={saveConfigForm} class="space-y-4">
			<div class="panel panel-pad space-y-4">
				<label class="switch-row">
					<div>
						<p class="switch-row-title">Enable Keypad</p>
						<p class="switch-row-sub">Adds the HomeKit Access Code service and initializes the keypad hardware</p>
					</div>
					<input type="checkbox" class="switch" bind:checked={config.keypadEnabled} />
				</label>

				{#if config.keypadEnabled}
					<div class="space-y-4">
						<div class="grid gap-4 md:grid-cols-2">
							<div class="field">
								<label class="field-label" for="keypad-layout">Layout</label>
								<select id="keypad-layout" bind:value={config.keypadLayout} class="select">
									<option value={0}>5x3 with doorbell row</option>
									<option value={1}>4x4 (A-D)</option>
								</select>
							</div>
							<div class="field">
								<label class="field-label" for="keypad-doorbell">Doorbell Key</label>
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

						<div class="subpanel space-y-3">
							<h3 class="text-xs font-semibold text-muted">Matrix wiring</h3>
							<div class="grid gap-4 md:grid-cols-2">
								<div class="field">
									<label class="field-label" for="keypad-rows">Row GPIO Pins</label>
									<input
										id="keypad-rows"
										type="text"
										value={(config.keypadRowPins ?? [39, 40, 41, 42, 45]).join(', ')}
										oninput={(e) => {
											const pins = e.currentTarget.value.split(',').map((v) => parseInt(v.trim(), 10));
											if (pins.length === 5 && pins.every((p) => !isNaN(p) && p >= 0 && p <= 255)) {
												config.keypadRowPins = [pins[0], pins[1], pins[2], pins[3], pins[4]];
												e.currentTarget.setCustomValidity('');
											} else {
												e.currentTarget.setCustomValidity('Enter exactly 5 comma-separated pin numbers');
											}
										}}
										placeholder="39, 40, 41, 42, 45"
										class="input font-mono"
									/>
									<span class="field-help">Five comma-separated pin numbers.</span>
								</div>
								<div class="field">
									<label class="field-label" for="keypad-cols">Column GPIO Pins</label>
									<input
										id="keypad-cols"
										type="text"
										value={(config.keypadColumnPins ?? [46, 47, 48, 255]).join(', ')}
										oninput={(e) => {
											const pins = e.currentTarget.value.split(',').map((v) => parseInt(v.trim(), 10));
											if (pins.length === 4 && pins.every((p) => !isNaN(p) && p >= 0 && p <= 255)) {
												config.keypadColumnPins = [pins[0], pins[1], pins[2], pins[3]];
												e.currentTarget.setCustomValidity('');
											} else {
												e.currentTarget.setCustomValidity('Enter exactly 4 comma-separated pin numbers (255 for unused)');
											}
										}}
										placeholder="46, 47, 48, 255"
										class="input font-mono"
									/>
									<span class="field-help">Four comma-separated pins (255 for unused).</span>
								</div>
								<div class="field">
									<label class="field-label" for="keypad-level">Input Active Level</label>
									<select id="keypad-level" bind:value={config.keypadActiveLevel} class="select">
										<option value={0}>Active Low</option>
										<option value={1}>Active High</option>
									</select>
								</div>
								<div class="field">
									<label class="field-label" for="keypad-debounce">Debounce Ticks</label>
									<input
										id="keypad-debounce"
										type="number"
										min="1"
										max="255"
										bind:value={config.keypadDebounceTicks}
										class="input"
									/>
								</div>
							</div>
						</div>

						<div class="subpanel space-y-3">
							<h3 class="text-xs font-semibold text-muted">Access-code rules</h3>
							<div class="grid gap-4 sm:grid-cols-3">
								<div class="field">
									<label class="field-label" for="keypad-min">Min Code Length</label>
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
									<label class="field-label" for="keypad-max">Max Code Length</label>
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
									<label class="field-label" for="keypad-count">Max Stored Codes</label>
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
						</div>

						<div class="alert alert-warning" role="alert">
							<span class="mt-0.5 shrink-0 font-semibold">!</span>
							<div>
								<p class="font-semibold">Device Reboot Required</p>
								<p class="text-xs text-muted">Keypad settings require a device reboot to take effect.</p>
							</div>
						</div>
					</div>
				{/if}
			</div>

			<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply keypad settings." />
		</form>
	{/if}
</div>
