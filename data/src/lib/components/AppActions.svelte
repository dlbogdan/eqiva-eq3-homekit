<script lang="ts">
	import { saveConfig } from '$lib/services/api';
	import type { ActionsConfig } from '$lib/types/api';
	import { diff } from '$lib/utils/objDiff';
	import { setPageDirty } from '$lib/stores/dirtyGuard.svelte';
	import LedEventEditor from './LedEventEditor.svelte';
	import RouteError from './RouteError.svelte';
	import SaveBar from './SaveBar.svelte';

	let {
		actions = null,
		error = null
	}: { actions?: ActionsConfig | null; error?: string | null } = $props();

	// svelte-ignore state_referenced_locally
	let baseline = $state<ActionsConfig>(actions ? $state.snapshot(actions) : ({} as ActionsConfig));
	// svelte-ignore state_referenced_locally
	let config = $state<ActionsConfig>(actions ? $state.snapshot(actions) : ({} as ActionsConfig));

	const dirty = $derived(
		Boolean(actions) &&
			Object.keys(diff($state.snapshot(baseline), $state.snapshot(config))).length > 0
	);

	$effect(() => {
		setPageDirty(dirty);
		return () => setPageDirty(false);
	});

	const pinLabel = (pin: number | undefined) =>
		pin === undefined || pin === 255 ? 'Disabled' : `GPIO ${pin}`;
	const levelLabel = (high: boolean | undefined) => (high ? 'HIGH' : 'LOW');
	const momentaryLabel = (mode: number | undefined) =>
		['Off', 'Home app only', 'HomeKey only', 'Both'][mode ?? 0] ?? `Mode ${mode}`;

	async function saveActionsConfig(e: Event) {
		e.preventDefault();
		if (!actions) return;
		const payload = diff($state.snapshot(baseline), $state.snapshot(config));
		if (Object.keys(payload).length === 0) return;
		try {
			const result = await saveConfig('actions', payload);
			if (result.success) {
				baseline = $state.snapshot(result.data);
				config = $state.snapshot(result.data);
			}
		} catch (e) {
			console.error(e);
		}
	}

	const resetForm = (): void => {
		config = $state.snapshot(baseline);
	};
</script>

<div class="page">
	<div class="page-head">
		<h1 class="page-title">Indicators &amp; Triggers</h1>
	</div>

	{#if !actions && error}
		<RouteError {error} />
	{:else if actions}
		<form onsubmit={saveActionsConfig} class="space-y-4">
			<section class="panel panel-pad" aria-labelledby="led-heading">
				<h2 id="led-heading" class="panel-title">Status LED</h2>
				<div class="mt-4 grid max-w-md gap-4 sm:grid-cols-2">
					<div class="field">
						<label class="field-label" for="pixel-pin">GPIO pin</label>
						<input id="pixel-pin" type="number" bind:value={config.nfcNeopixelPin} placeholder="8" class="input" />
					</div>
					<div class="field">
						<label class="field-label" for="pixel-type">Pixel type</label>
						<select id="pixel-type" bind:value={config.neoPixelType} class="select">
							<option value={0}>RGB</option>
							<option value={1}>RBG</option>
							<option value={2}>BRG</option>
							<option value={3}>BGR</option>
							<option value={4}>GBR</option>
							<option value={5}>GRB</option>
						</select>
					</div>
				</div>

				<div class="mt-3">
					<LedEventEditor
						id="pixel-success"
						title="Auth success"
						bind:color={config.neopixelSuccessColor}
						bind:time={config.neopixelSuccessTime}
					/>
					<LedEventEditor
						id="pixel-fail"
						title="Auth failure"
						bind:color={config.neopixelFailureColor}
						bind:time={config.neopixelFailTime}
					/>
					<LedEventEditor
						id="pixel-tag"
						title="NFC tag event"
						bind:color={config.neopixelTagEventColor}
						bind:time={config.neopixelTagEventTime}
					/>
				</div>
			</section>

			<section class="panel panel-pad" aria-labelledby="gpio-heading">
				<h2 id="gpio-heading" class="panel-title">GPIO outputs</h2>

				<div class="mt-2">
					<details class="disclosure">
						<summary>
							Auth success
							<span class="ml-auto whitespace-nowrap text-[11.5px] font-normal text-muted">{pinLabel(config.nfcSuccessPin)} · {levelLabel(config.nfcSuccessHL)} · {config.nfcSuccessTime} ms</span>
						</summary>
						<div class="disclosure-body grid gap-4 sm:grid-cols-3">
							<div class="field"><label class="field-label" for="nfc-success-pin">GPIO pin</label><input id="nfc-success-pin" type="number" bind:value={config.nfcSuccessPin} placeholder="2" class="input" /></div>
							<div class="field"><label class="field-label" for="nfc-success-time">Duration (ms)</label><input id="nfc-success-time" type="number" bind:value={config.nfcSuccessTime} placeholder="1000" class="input" /></div>
							<div class="field"><label class="field-label" for="nfc-success-level">GPIO state</label><select id="nfc-success-level" bind:value={config.nfcSuccessHL} class="select"><option value={false}>LOW</option><option value={true}>HIGH</option></select></div>
						</div>
					</details>

					<details class="disclosure">
						<summary>
							Auth failure
							<span class="ml-auto whitespace-nowrap text-[11.5px] font-normal text-muted">{pinLabel(config.nfcFailPin)} · {levelLabel(config.nfcFailHL)} · {config.nfcFailTime} ms</span>
						</summary>
						<div class="disclosure-body grid gap-4 sm:grid-cols-3">
							<div class="field"><label class="field-label" for="nfc-fail-pin">GPIO pin</label><input id="nfc-fail-pin" type="number" bind:value={config.nfcFailPin} placeholder="2" class="input" /></div>
							<div class="field"><label class="field-label" for="nfc-fail-time">Duration (ms)</label><input id="nfc-fail-time" type="number" bind:value={config.nfcFailTime} placeholder="1000" class="input" /></div>
							<div class="field"><label class="field-label" for="nfc-fail-level">GPIO state</label><select id="nfc-fail-level" bind:value={config.nfcFailHL} class="select"><option value={false}>LOW</option><option value={true}>HIGH</option></select></div>
						</div>
					</details>

					<details class="disclosure">
						<summary>
							NFC tag event
							<span class="ml-auto whitespace-nowrap text-[11.5px] font-normal text-muted">{pinLabel(config.tagEventPin)} · {levelLabel(config.tagEventHL)} · {config.tagEventTimeout} ms</span>
						</summary>
						<div class="disclosure-body grid gap-4 sm:grid-cols-3">
							<div class="field"><label class="field-label" for="tag-event-pin">GPIO pin</label><input id="tag-event-pin" type="number" bind:value={config.tagEventPin} placeholder="2" class="input" /></div>
							<div class="field"><label class="field-label" for="tag-event-timeout">Duration (ms)</label><input id="tag-event-timeout" type="number" bind:value={config.tagEventTimeout} placeholder="1000" class="input" /></div>
							<div class="field"><label class="field-label" for="tag-event-level">GPIO state</label><select id="tag-event-level" bind:value={config.tagEventHL} class="select"><option value={false}>LOW</option><option value={true}>HIGH</option></select></div>
						</div>
					</details>

					<details class="disclosure">
						<summary>
							Lock state output
							<span class="ml-auto whitespace-nowrap text-[11.5px] font-normal text-muted">{pinLabel(config.gpioActionPin)} · {momentaryLabel(config.gpioActionMomentaryEnabled)}</span>
						</summary>
						<div class="disclosure-body grid gap-4 sm:grid-cols-2 lg:grid-cols-3">
							<div class="field"><label class="field-label" for="state-pin">GPIO pin</label><input id="state-pin" type="number" bind:value={config.gpioActionPin} placeholder="2" class="input" /></div>
							<div class="field"><label class="field-label" for="state-locked">Locked state</label><select id="state-locked" bind:value={config.gpioActionLockState} class="select"><option value={false}>LOW</option><option value={true}>HIGH</option></select></div>
							<div class="field"><label class="field-label" for="state-unlocked">Unlocked state</label><select id="state-unlocked" bind:value={config.gpioActionUnlockState} class="select"><option value={false}>LOW</option><option value={true}>HIGH</option></select></div>
							<div class="field"><label class="field-label" for="state-homekey">Controlled by HomeKey</label><select id="state-homekey" bind:value={config.hkGpioControlledState} class="select"><option value={false}>Disabled</option><option value={true}>Enabled</option></select></div>
							<div class="field"><label class="field-label" for="state-momentary">Momentary pulse</label><select id="state-momentary" bind:value={config.gpioActionMomentaryEnabled} class="select"><option value={0}>Disabled</option><option value={1}>Home app only</option><option value={2}>HomeKey only</option><option value={3}>Home app + HomeKey</option></select></div>
							<div class="field"><label class="field-label" for="state-momentary-timeout">Momentary timeout (ms)</label><input id="state-momentary-timeout" type="number" bind:value={config.gpioActionMomentaryTimeout} placeholder="5000" class="input" /></div>
						</div>
					</details>

					<details class="disclosure">
						<summary>Second action on HomeKey success</summary>
						<div class="disclosure-body grid gap-4 sm:grid-cols-2 lg:grid-cols-3">
							<div class="field"><label class="field-label" for="alt-init-pin">Initiator pin</label><input id="alt-init-pin" type="number" bind:value={config.hkAltActionInitPin} placeholder="255" min="0" max="255" class="input" /></div>
							<div class="field"><label class="field-label" for="alt-init-timeout">Initiator timeout (ms)</label><input id="alt-init-timeout" type="number" bind:value={config.hkAltActionInitTimeout} placeholder="5000" min="0" max="10000" class="input" /></div>
							<div class="field"><label class="field-label" for="alt-led-pin">Feedback LED pin</label><input id="alt-led-pin" type="number" bind:value={config.hkAltActionInitLedPin} placeholder="255" min="0" max="255" class="input" /></div>
							<div class="field"><label class="field-label" for="alt-gpio-pin">GPIO pin</label><input id="alt-gpio-pin" type="number" bind:value={config.hkAltActionPin} placeholder="2" class="input" /></div>
							<div class="field"><label class="field-label" for="alt-timeout">Duration (ms)</label><input id="alt-timeout" type="number" bind:value={config.hkAltActionTimeout} placeholder="1000" class="input" /></div>
							<div class="field"><label class="field-label" for="alt-state">GPIO state</label><select id="alt-state" bind:value={config.hkAltActionGpioState} class="select"><option value={0}>LOW</option><option value={1}>HIGH</option></select></div>
						</div>
					</details>
				</div>
			</section>

			<SaveBar
				{dirty}
				onReset={resetForm}
				submitLabel="Save changes"
				note="Applies immediately. Changing a pin or pixel type restarts the device."
			/>
		</form>
	{/if}
</div>
