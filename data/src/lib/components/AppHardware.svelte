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
		<h1 class="page-title">Peripherals</h1>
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

			<section class="panel panel-pad space-y-4" aria-labelledby="board-heading">
				<h2 id="board-heading" class="panel-title">Board &amp; radio</h2>

				<div class="field max-w-sm">
					<label class="field-label" for="ble-tx-power">Bluetooth TX power (dBm)</label>
					<input
						id="ble-tx-power"
						type="number"
						step="1"
						bind:value={config.bleTxPowerDbm}
						class="input"
					/>
					<p class="field-help">Snapped to the nearest supported level. Applies after reboot.</p>
				</div>

				<div class="space-y-3 border-t border-line pt-4">
					<div>
						<h3 class="text-xs font-semibold text-muted">Hardware quirks</h3>
						<p class="field-help">Work around boards that are unstable at full Wi-Fi transmit power.</p>
					</div>
					<label class="switch-row !border-0 !py-1">
						<div>
							<p class="switch-row-title">Limit Wi-Fi TX power</p>
							<p class="switch-row-sub">
								First-generation Unexpected Maker S3 boards fail above 14 dBm; the classic board is
								unstable above 11 dBm.
							</p>
						</div>
						<input
							type="checkbox"
							class="switch"
							bind:checked={config.wifiTxPowerLimitEnabled}
						/>
					</label>
					{#if config.wifiTxPowerLimitEnabled}
						<div class="field max-w-sm">
							<label class="field-label" for="wifi-tx-power">Wi-Fi TX ceiling</label>
							<select
								id="wifi-tx-power"
								class="select"
								value={config.wifiTxPowerDbm}
								onchange={(e) => (config.wifiTxPowerDbm = Number(e.currentTarget.value))}
							>
								<option value={11}>11 dBm (default)</option>
								<option value={14}>14 dBm</option>
							</select>
							<p class="field-help">Applies to the station and setup AP after reboot.</p>
						</div>
					{/if}
				</div>

				<div class="border-t border-line pt-4">
					<h3 class="text-xs font-semibold text-muted">HomeSpan pins</h3>
					<div class="mt-3 grid gap-4 sm:grid-cols-2">
						<div class="field">
							<label class="field-label" for="control-pin">Control GPIO pin</label>
							<input id="control-pin" type="number" bind:value={config.controlPin} class="input" />
						</div>
						<div class="field">
							<label class="field-label" for="status-pin">Status LED GPIO pin</label>
							<input id="status-pin" type="number" bind:value={config.hsStatusPin} class="input" />
						</div>
					</div>
				</div>
			</section>

			<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply peripheral settings." />
		</form>
	{/if}
</div>
