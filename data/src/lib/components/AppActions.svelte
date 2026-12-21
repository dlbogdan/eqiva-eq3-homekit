<script lang="ts">
	import { saveConfig } from '$lib/services/api';
	import type { ActionsConfig } from '$lib/types/api';
	import { diff } from '$lib/utils/objDiff';
	import { setPageDirty } from '$lib/stores/dirtyGuard.svelte';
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

	const rgb = (color: [number, number][] | undefined) =>
		`rgb(${color?.[0]?.[1] ?? 0}, ${color?.[1]?.[1] ?? 0}, ${color?.[2]?.[1] ?? 0})`;

	const hex = (color: [number, number][] | undefined) =>
		'#' +
		[0, 1, 2]
			.map((i) => (color?.[i]?.[1] ?? 0).toString(16).padStart(2, '0'))
			.join('');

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
		<div>
			<h1 class="page-title">Indicators &amp; Triggers</h1>
			<p class="page-sub">Outputs that react to HomeKey, NFC tag, and lock-state events.</p>
		</div>
	</div>

	{#if !actions && error}
		<RouteError {error} />
	{:else if actions}
		<form onsubmit={saveActionsConfig} class="space-y-4">
			<!-- NeoPixel status LED -->
			<div class="panel panel-pad space-y-4">
				<div>
					<h2 class="panel-title">NeoPixel status LED</h2>
					<p class="panel-sub">One addressable LED for visual feedback.</p>
				</div>

				<div class="grid gap-4 md:grid-cols-2">
					<div class="field">
						<label class="field-label" for="pixel-pin">GPIO Pin</label>
						<input
							id="pixel-pin"
							type="number"
							bind:value={config.nfcNeopixelPin}
							placeholder="8"
							class="input"
						/>
					</div>
					<div class="field">
						<label class="field-label" for="pixel-type">Pixel Type</label>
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

				<div class="grid gap-3 lg:grid-cols-3">
					<!-- Auth Success -->
					<div class="subpanel space-y-3">
						<div class="flex items-center justify-between gap-2">
							<h3 class="text-xs font-semibold">Auth Success</h3>
							<span class="flex items-center gap-1.5">
								<span class="font-mono text-[11.5px] text-muted">{hex(config.neopixelSuccessColor)}</span>
								<span class="size-5 rounded border border-line" style="background:{rgb(config.neopixelSuccessColor)}"></span>
							</span>
						</div>
						<div class="field">
							<label class="field-label" for="pixel-success-ms">Timeout (ms)</label>
							<input id="pixel-success-ms" type="number" bind:value={config.neopixelSuccessTime} placeholder="1000" class="input" />
						</div>
						<div class="grid grid-cols-3 gap-2">
							<div class="field">
								<label class="field-label text-xs" for="pixel-success-r">R</label>
								<input id="pixel-success-r" type="number" min="0" max="255" bind:value={config.neopixelSuccessColor[0][1]} placeholder="255" class="input" />
							</div>
							<div class="field">
								<label class="field-label text-xs" for="pixel-success-g">G</label>
								<input id="pixel-success-g" type="number" min="0" max="255" bind:value={config.neopixelSuccessColor[1][1]} placeholder="255" class="input" />
							</div>
							<div class="field">
								<label class="field-label text-xs" for="pixel-success-b">B</label>
								<input id="pixel-success-b" type="number" min="0" max="255" bind:value={config.neopixelSuccessColor[2][1]} placeholder="255" class="input" />
							</div>
						</div>
					</div>

					<!-- Auth Failure -->
					<div class="subpanel space-y-3">
						<div class="flex items-center justify-between gap-2">
							<h3 class="text-xs font-semibold">Auth Failure</h3>
							<span class="flex items-center gap-1.5">
								<span class="font-mono text-[11.5px] text-muted">{hex(config.neopixelFailureColor)}</span>
								<span class="size-5 rounded border border-line" style="background:{rgb(config.neopixelFailureColor)}"></span>
							</span>
						</div>
						<div class="field">
							<label class="field-label" for="pixel-fail-ms">Timeout (ms)</label>
							<input id="pixel-fail-ms" type="number" bind:value={config.neopixelFailTime} placeholder="1000" class="input" />
						</div>
						<div class="grid grid-cols-3 gap-2">
							<div class="field">
								<label class="field-label text-xs" for="pixel-fail-r">R</label>
								<input id="pixel-fail-r" type="number" min="0" max="255" bind:value={config.neopixelFailureColor[0][1]} placeholder="255" class="input" />
							</div>
							<div class="field">
								<label class="field-label text-xs" for="pixel-fail-g">G</label>
								<input id="pixel-fail-g" type="number" min="0" max="255" bind:value={config.neopixelFailureColor[1][1]} placeholder="255" class="input" />
							</div>
							<div class="field">
								<label class="field-label text-xs" for="pixel-fail-b">B</label>
								<input id="pixel-fail-b" type="number" min="0" max="255" bind:value={config.neopixelFailureColor[2][1]} placeholder="255" class="input" />
							</div>
						</div>
					</div>

					<!-- Tag Event -->
					<div class="subpanel space-y-3">
						<div class="flex items-center justify-between gap-2">
							<h3 class="text-xs font-semibold">NFC Tag Event</h3>
							<span class="flex items-center gap-1.5">
								<span class="font-mono text-[11.5px] text-muted">{hex(config.neopixelTagEventColor)}</span>
								<span class="size-5 rounded border border-line" style="background:{rgb(config.neopixelTagEventColor)}"></span>
							</span>
						</div>
						<div class="field">
							<label class="field-label" for="pixel-tag-ms">Timeout (ms)</label>
							<input id="pixel-tag-ms" type="number" bind:value={config.neopixelTagEventTime} placeholder="1000" class="input" />
						</div>
						<div class="grid grid-cols-3 gap-2">
							<div class="field">
								<label class="field-label text-xs" for="pixel-tag-r">R</label>
								<input id="pixel-tag-r" type="number" min="0" max="255" bind:value={config.neopixelTagEventColor[0][1]} placeholder="255" class="input" />
							</div>
							<div class="field">
								<label class="field-label text-xs" for="pixel-tag-g">G</label>
								<input id="pixel-tag-g" type="number" min="0" max="255" bind:value={config.neopixelTagEventColor[1][1]} placeholder="255" class="input" />
							</div>
							<div class="field">
								<label class="field-label text-xs" for="pixel-tag-b">B</label>
								<input id="pixel-tag-b" type="number" min="0" max="255" bind:value={config.neopixelTagEventColor[2][1]} placeholder="255" class="input" />
							</div>
						</div>
					</div>
				</div>
			</div>

			<!-- GPIO outputs -->
			<div class="panel panel-pad space-y-5">
				<div>
					<h2 class="panel-title">GPIO outputs</h2>
					<p class="panel-sub">Pulse a GPIO pin when an event occurs. Timeouts are in milliseconds.</p>
				</div>

				<section class="space-y-3">
					<h3 class="text-xs font-semibold uppercase tracking-wide text-muted">HomeKey authentication</h3>
					<div class="grid gap-3 md:grid-cols-2">
						<div class="subpanel space-y-3">
							<h4 class="text-xs font-semibold">Auth Success</h4>
							<div class="grid grid-cols-2 gap-2">
								<div class="field">
									<label class="field-label" for="nfc-success-pin">GPIO Pin</label>
									<input id="nfc-success-pin" type="number" bind:value={config.nfcSuccessPin} placeholder="2" class="input" />
								</div>
								<div class="field">
									<label class="field-label" for="nfc-success-time">Timeout (ms)</label>
									<input id="nfc-success-time" type="number" bind:value={config.nfcSuccessTime} placeholder="1000" class="input" />
								</div>
							</div>
							<div class="field">
								<label class="field-label" for="nfc-success-level">GPIO State</label>
								<select id="nfc-success-level" bind:value={config.nfcSuccessHL} class="select">
									<option value={false}>LOW</option>
									<option value={true}>HIGH</option>
								</select>
							</div>
						</div>
						<div class="subpanel space-y-3">
							<h4 class="text-xs font-semibold">Auth Failure</h4>
							<div class="grid grid-cols-2 gap-2">
								<div class="field">
									<label class="field-label" for="nfc-fail-pin">GPIO Pin</label>
									<input id="nfc-fail-pin" type="number" bind:value={config.nfcFailPin} placeholder="2" class="input" />
								</div>
								<div class="field">
									<label class="field-label" for="nfc-fail-time">Timeout (ms)</label>
									<input id="nfc-fail-time" type="number" bind:value={config.nfcFailTime} placeholder="1000" class="input" />
								</div>
							</div>
							<div class="field">
								<label class="field-label" for="nfc-fail-level">GPIO State</label>
								<select id="nfc-fail-level" bind:value={config.nfcFailHL} class="select">
									<option value={false}>LOW</option>
									<option value={true}>HIGH</option>
								</select>
							</div>
						</div>
					</div>
				</section>

				<section class="space-y-3">
					<h3 class="text-xs font-semibold uppercase tracking-wide text-muted">NFC tag event</h3>
					<div class="grid gap-3 sm:grid-cols-2 md:grid-cols-3">
						<div class="field">
							<label class="field-label" for="tag-event-pin">GPIO Pin</label>
							<input id="tag-event-pin" type="number" bind:value={config.tagEventPin} placeholder="2" class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="tag-event-timeout">Timeout (ms)</label>
							<input id="tag-event-timeout" type="number" bind:value={config.tagEventTimeout} placeholder="1000" class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="tag-event-level">GPIO State</label>
							<select id="tag-event-level" bind:value={config.tagEventHL} class="select">
								<option value={false}>LOW</option>
								<option value={true}>HIGH</option>
							</select>
						</div>
					</div>
				</section>

				<details class="subpanel">
					<summary class="text-xs font-semibold text-muted">Second action on HomeKey success (advanced)</summary>
					<div class="mt-3 grid gap-3 sm:grid-cols-2 lg:grid-cols-3">
						<div class="field">
							<label class="field-label" for="alt-init-pin">Initiator Pin</label>
							<input id="alt-init-pin" type="number" bind:value={config.hkAltActionInitPin} placeholder="255" min="0" max="255" class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="alt-init-timeout">Initiator Timeout (ms)</label>
							<input id="alt-init-timeout" type="number" bind:value={config.hkAltActionInitTimeout} placeholder="5000" min="0" max="10000" class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="alt-led-pin">Feedback LED Pin</label>
							<input id="alt-led-pin" type="number" bind:value={config.hkAltActionInitLedPin} placeholder="255" min="0" max="255" class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="alt-gpio-pin">GPIO Pin</label>
							<input id="alt-gpio-pin" type="number" bind:value={config.hkAltActionPin} placeholder="2" class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="alt-timeout">Timeout (ms)</label>
							<input id="alt-timeout" type="number" bind:value={config.hkAltActionTimeout} placeholder="1000" class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="alt-state">GPIO State</label>
							<select id="alt-state" bind:value={config.hkAltActionGpioState} class="select">
								<option value={0}>LOW</option>
								<option value={1}>HIGH</option>
							</select>
						</div>
					</div>
				</details>

				<section class="space-y-3">
					<h3 class="text-xs font-semibold uppercase tracking-wide text-muted">Lock state output</h3>
					<div class="grid gap-3 sm:grid-cols-2 lg:grid-cols-4">
						<div class="field">
							<label class="field-label" for="state-pin">GPIO Pin</label>
							<input id="state-pin" type="number" bind:value={config.gpioActionPin} placeholder="2" class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="state-locked">GPIO State - Locked</label>
							<select id="state-locked" bind:value={config.gpioActionLockState} class="select">
								<option value={false}>LOW</option>
								<option value={true}>HIGH</option>
							</select>
						</div>
						<div class="field">
							<label class="field-label" for="state-unlocked">GPIO State - Unlocked</label>
							<select id="state-unlocked" bind:value={config.gpioActionUnlockState} class="select">
								<option value={false}>LOW</option>
								<option value={true}>HIGH</option>
							</select>
						</div>
						<div class="field">
							<label class="field-label" for="state-homekey">Controlled by HomeKey</label>
							<select id="state-homekey" bind:value={config.hkGpioControlledState} class="select">
								<option value={false}>Disabled</option>
								<option value={true}>Enabled</option>
							</select>
						</div>
						<div class="field">
							<label class="field-label" for="state-momentary">Momentary pulse mode</label>
							<select id="state-momentary" bind:value={config.gpioActionMomentaryEnabled} class="select">
								<option value={0}>Disabled</option>
								<option value={1}>Home App Only</option>
								<option value={2}>Home Key Only</option>
								<option value={3}>Home App + Home Key</option>
							</select>
						</div>
						<div class="field">
							<label class="field-label" for="state-momentary-timeout">Momentary timeout (ms)</label>
							<input
								id="state-momentary-timeout"
								type="number"
								bind:value={config.gpioActionMomentaryTimeout}
								placeholder="5000"
								class="input"
							/>
						</div>
					</div>
				</section>
			</div>

			<SaveBar
				{dirty}
				onReset={resetForm}
				submitLabel="Save changes"
				note="Applies immediately. Changing a pin or pixel type restarts the device."
			/>
		</form>
	{/if}
</div>
