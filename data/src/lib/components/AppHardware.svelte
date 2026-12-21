<script lang="ts">
	import { saveConfig } from '$lib/services/api';
	import type { EthConfig, MiscConfig, NfcGpioPinsPreset } from '$lib/types/api';
	import { diff } from '$lib/utils/objDiff';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { setPageDirty } from '$lib/stores/dirtyGuard.svelte';
	import HardwareConfig from '$lib/components/HardwareConfig.svelte';
	import RouteError from './RouteError.svelte';
	import SaveBar from './SaveBar.svelte';

	let {
		misc = null,
		eth = null,
		nfcPresets = null,
		nfcConnected = undefined,
		error = null
	}: {
		misc?: MiscConfig | null;
		eth?: EthConfig | null;
		nfcPresets?: NfcGpioPinsPreset | null;
		nfcConnected?: boolean;
		error?: string | null;
	} = $props();

	// svelte-ignore state_referenced_locally
	let baseline = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));
	// svelte-ignore state_referenced_locally
	let config = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));

	const dirty = $derived(
		Boolean(misc) &&
			Object.keys(diff($state.snapshot(baseline), $state.snapshot(config))).length > 0
	);

	$effect(() => {
		setPageDirty(dirty);
		return () => setPageDirty(false);
	});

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
			<h1 class="page-title">Peripherals</h1>
			<p class="page-sub">Wiring, buses, pins, and radio settings for NFC, Ethernet, and HomeSpan.</p>
		</div>
	</div>

	{#if !misc && error}
		<RouteError {error} />
	{:else if misc}
		<form onsubmit={saveConfigForm} class="space-y-4">
			<div class="panel panel-pad">
				<HardwareConfig
					bind:nfcGpioPins={config.nfcGpioPins}
					bind:nfcPinsPreset={config.nfcPinsPreset}
					nfcPresets={nfcPresets}
					bind:nfcReaderType={config.nfcReaderType}
					bind:nfcIrqPin={config.nfcIrqPin}
					bind:nfcVenPin={config.nfcVenPin}
					bind:ethernetEnabled={config.ethernetEnabled}
					bind:ethActivePreset={config.ethActivePreset}
					bind:ethPhyType={config.ethPhyType}
					bind:ethSpiBus={config.ethSpiBus}
					bind:ethRmiiConfig={config.ethRmiiConfig}
					bind:ethSpiConfig={config.ethSpiConfig}
					ethConfig={eth}
					{nfcConnected}
					bind:nfcFastPollingEnabled={config.nfcFastPollingEnabled}
					bind:overrideStrappingRestriction={config.overrideStrappingRestriction}
				/>
			</div>

			<div class="panel panel-pad space-y-4">
				<div>
					<h2 class="panel-title">Board &amp; radio</h2>
					<p class="panel-sub">Bluetooth transmit power and HomeSpan indicator/control pins.</p>
				</div>

				<div class="field max-w-sm">
					<label class="field-label" for="ble-tx-power">Bluetooth TX Power (dBm)</label>
					<input
						id="ble-tx-power"
						type="number"
						step="1"
						bind:value={config.bleTxPowerDbm}
						class="input"
					/>
					<p class="field-help">
						Requested BLE TX power in dBm; snapped to the nearest supported level, saved in
						NVS, applied after reboot.
					</p>
				</div>

				<div class="subpanel space-y-3">
					<h3 class="text-xs font-semibold text-muted">HomeSpan pins</h3>
					<div class="grid gap-4 sm:grid-cols-2">
						<div class="field">
							<label class="field-label" for="control-pin">Control GPIO Pin</label>
							<input id="control-pin" type="number" bind:value={config.controlPin} class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="status-pin">Status LED GPIO Pin</label>
							<input id="status-pin" type="number" bind:value={config.hsStatusPin} class="input" />
						</div>
					</div>
				</div>
			</div>

			<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply peripheral settings." />
		</form>
	{/if}
</div>
