<script lang="ts">
	import { saveConfig } from '$lib/services/api';
	import type { EthConfig, MiscConfig, NfcGpioPinsPreset } from '$lib/types/api';
	import { diff } from '$lib/utils/objDiff';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import HardwareConfig from '$lib/components/HardwareConfig.svelte';
	import SaveBar from './SaveBar.svelte';

	let {
		misc = null,
		eth = null,
		nfcPresets = null,
		nfcConnected = false,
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

	const handleNfcPresetChange = (preset: number) => {
		config.nfcPinsPreset = preset;
		if (preset !== 255 && nfcPresets) {
			const presetData = nfcPresets.presets[preset];
			if (presetData) {
				config.nfcGpioPins = [
					presetData.gpioPins[0],
					presetData.gpioPins[1],
					presetData.gpioPins[2],
					presetData.gpioPins[3]
				];
				if (presetData.type === 1) {
					config.nfcIrqPin = presetData.irqPin;
					config.nfcVenPin = presetData.venPin;
				}
			}
		} else if (preset === 255 && baseline) {
			config.nfcGpioPins = [
				baseline.nfcGpioPins[0],
				baseline.nfcGpioPins[1],
				baseline.nfcGpioPins[2],
				baseline.nfcGpioPins[3]
			];
			if (config.nfcReaderType === 1) {
				config.nfcIrqPin = baseline.nfcIrqPin;
				config.nfcVenPin = baseline.nfcVenPin;
			}
		}
	};

	const handleEthPresetChange = (preset: number) => {
		config.ethActivePreset = preset;
		if (preset !== 255 && eth?.boardPresets) {
			const presetData = eth.boardPresets[preset];
			if (presetData) {
				config.ethPhyType = presetData.ethChip.phy_type;
				if (presetData.spi_conf) {
					config.ethSpiConfig = [
						presetData.spi_conf.spi_freq_mhz,
						presetData.spi_conf.pin_cs,
						presetData.spi_conf.pin_irq,
						presetData.spi_conf.pin_rst,
						presetData.spi_conf.pin_sck,
						presetData.spi_conf.pin_miso,
						presetData.spi_conf.pin_mosi
					];
					config.ethRmiiConfig = baseline?.ethRmiiConfig
						? [
								baseline.ethRmiiConfig[0],
								baseline.ethRmiiConfig[1],
								baseline.ethRmiiConfig[2],
								baseline.ethRmiiConfig[3],
								baseline.ethRmiiConfig[4]
							]
						: [0, -1, -1, -1, 0];
				}
				if (presetData.rmii_conf) {
					config.ethRmiiConfig = [
						presetData.rmii_conf.phy_addr,
						presetData.rmii_conf.pin_mcd,
						presetData.rmii_conf.pin_mdio,
						presetData.rmii_conf.pin_power,
						presetData.rmii_conf.pin_rmii_clock
					];
					config.ethSpiConfig = baseline?.ethSpiConfig
						? [
								baseline.ethSpiConfig[0],
								baseline.ethSpiConfig[1],
								baseline.ethSpiConfig[2],
								baseline.ethSpiConfig[3],
								baseline.ethSpiConfig[4],
								baseline.ethSpiConfig[5],
								baseline.ethSpiConfig[6]
							]
						: [20, -1, -1, -1, -1, -1, -1];
				}
			}
		}
	};

	// Apply saved presets when the page loads.
	$effect(() => {
		if (baseline?.ethActivePreset !== undefined && baseline.ethActivePreset !== 255 && misc) {
			handleEthPresetChange(baseline.ethActivePreset);
		}
	});

	// Apply user-driven preset selection.
	$effect(() => {
		const preset = config?.ethActivePreset;
		if (preset !== undefined && misc) {
			handleEthPresetChange(preset);
		}
	});

	// Apply saved/selected NFC preset.
	$effect(() => {
		const preset = config?.nfcPinsPreset;
		if (preset !== undefined && misc) {
			handleNfcPresetChange(preset);
		}
	});

	// Changing reader type resets the preset to custom (255).
	// svelte-ignore state_referenced_locally
	let prevNfcReaderType = $state(config?.nfcReaderType);
	$effect(() => {
		const current = config?.nfcReaderType;
		if (current !== prevNfcReaderType) {
			prevNfcReaderType = current;
			config.nfcPinsPreset = 255;
		}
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
			<p class="page-sub">Wiring, buses, board pins, and radio settings for the NFC reader, Ethernet, and HomeSpan.</p>
		</div>
	</div>

	{#if !misc && error}
		<div class="alert alert-error"><span>Error: {error}</span></div>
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

				<div class="field max-w-xs">
					<label class="field-label" for="ble-tx-power">Bluetooth TX Power (dBm)</label>
					<input
						id="ble-tx-power"
						type="number"
						step="1"
						bind:value={config.bleTxPowerDbm}
						class="input"
					/>
					<p class="field-help">
						Requested BLE transmit power in dBm. The board snaps this to the nearest level its chip
						supports and saves that snapped value in NVS; the change applies after the reboot.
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
