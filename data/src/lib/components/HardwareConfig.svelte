<script lang="ts">
	import type { EthConfig, NfcGpioPinsPreset } from '$lib/types/api';
	import SpiEthernetNote from './SpiEthernetNote.svelte';
	import { route } from 'sv-router/generated';

	interface Props {
		nfcGpioPins: [number, number, number, number];
		nfcPinsPreset: number;
		nfcPresets: NfcGpioPinsPreset | null;
		nfcReaderType: number;
		nfcIrqPin: number;
		nfcVenPin: number;
		ethernetEnabled: boolean;
		ethActivePreset: number;
		ethPhyType: number;
		ethSpiBus: number;
		ethRmiiConfig: [number, number, number, number, number];
		ethSpiConfig: [number, number, number, number, number, number, number];
		ethConfig: EthConfig | null;
		nfcConnected?: boolean;
		loading?: boolean;
		nfcFastPollingEnabled: boolean;
		overrideStrappingRestriction: boolean;
	}

	let {
		nfcGpioPins = $bindable(),
		nfcPinsPreset = $bindable(),
		nfcPresets,
		nfcReaderType = $bindable(),
		nfcIrqPin = $bindable(),
		nfcVenPin = $bindable(),
		ethernetEnabled = $bindable(),
		ethActivePreset = $bindable(),
		ethPhyType = $bindable(),
		ethSpiBus = $bindable(),
		ethRmiiConfig = $bindable(),
		ethSpiConfig = $bindable(),
		ethConfig,
		nfcFastPollingEnabled = $bindable(false),
		overrideStrappingRestriction = $bindable(),
		nfcConnected = undefined,
		loading = false
	}: Props = $props();

	const isCaptivePortal = $derived(route.pathname.startsWith('/captive-portal'));
	const isI2cReader = $derived(nfcReaderType === 2);
	const nfcDisabled = $derived(nfcReaderType === 3);
	const pinLabels = $derived(
		isI2cReader ? ['SDA', 'SCL', '', ''] : ['SS', 'SCK', 'MISO', 'MOSI']
	);

	let currentEthChip = $derived(() => {
		if (ethPhyType !== undefined && ethConfig?.supportedChips) {
			return ethConfig.supportedChips[ethPhyType];
		}
		return null;
	});

	function changeNfcPreset(preset: number) {
		nfcPinsPreset = preset;
		if (preset !== 255 && nfcPresets?.presets?.[preset]) {
			const presetData = nfcPresets.presets[preset];
			nfcGpioPins = [
				presetData.gpioPins[0],
				presetData.gpioPins[1],
				presetData.gpioPins[2],
				presetData.gpioPins[3]
			];
			if (presetData.type === 1) {
				nfcIrqPin = presetData.irqPin;
				nfcVenPin = presetData.venPin;
			}
		}
	}

	function changeReaderType(value: number) {
		nfcReaderType = value;
		nfcPinsPreset = 255;
	}

	function changeEthPreset(preset: number) {
		ethActivePreset = preset;
		const presetData = preset !== 255 ? ethConfig?.boardPresets?.[preset] : null;
		if (!presetData) return;
		ethPhyType = presetData.ethChip.phy_type;
		if (presetData.spi_conf) {
			ethSpiConfig = [
				presetData.spi_conf.spi_freq_mhz,
				presetData.spi_conf.pin_cs,
				presetData.spi_conf.pin_irq,
				presetData.spi_conf.pin_rst,
				presetData.spi_conf.pin_sck,
				presetData.spi_conf.pin_miso,
				presetData.spi_conf.pin_mosi
			];
		}
		if (presetData.rmii_conf) {
			ethRmiiConfig = [
				presetData.rmii_conf.phy_addr,
				presetData.rmii_conf.pin_mcd,
				presetData.rmii_conf.pin_mdio,
				presetData.rmii_conf.pin_power,
				presetData.rmii_conf.pin_rmii_clock
			];
		}
	}
</script>

<div class="space-y-5">
	{#if ethernetEnabled && !currentEthChip()?.emac}
		<SpiEthernetNote spiNumBuses={ethConfig?.numSpiBuses ?? 1} selectedBus={ethSpiBus} />
	{/if}

	<!-- GPIO Allocation -->
	<section class="border-t border-line pt-5 first:border-t-0 first:pt-0">
		<label class="switch-row !border-0 !py-1">
			<div>
				<p class="switch-row-title">Override strapping pin restriction</p>
				<p class="switch-row-sub text-warn">Using a strapping pin can disrupt boot or operation.</p>
			</div>
			<input
				type="checkbox"
				class="switch"
				bind:checked={overrideStrappingRestriction}
				disabled={loading}
			/>
		</label>
	</section>

	<!-- NFC Reader -->
	<section class="space-y-4 border-t border-line pt-5">
		<div class="flex items-center justify-between gap-2">
			<h2 class="panel-title">NFC reader</h2>
			{#if !isCaptivePortal && !nfcDisabled}
				<div class="flex items-center gap-1.5" role="status">
					{#if nfcConnected === undefined}
						<span class="size-2 rounded-full bg-base-300"></span>
						<span class="text-xs text-muted">Checking…</span>
					{:else if nfcConnected}
						<span class="size-2 rounded-full bg-ok"></span>
						<span class="text-xs font-medium text-ok">Connected</span>
					{:else}
						<span class="size-2 rounded-full bg-bad"></span>
						<span class="text-xs font-medium text-bad">Disconnected</span>
					{/if}
				</div>
			{/if}
		</div>

		<div class="grid gap-4 sm:grid-cols-2">
			<div class="field">
				<label class="field-label" for="nfcReaderType">Reader type</label>
				<select
					id="nfcReaderType"
					value={nfcReaderType}
					onchange={(e) => changeReaderType(Number(e.currentTarget.value))}
					class="select"
					disabled={loading}
				>
					<option value={0}>PN532</option>
					<option value={1}>PN7161</option>
					<option value={2}>ST25R3916 (I2C)</option>
					<option value={3}>None</option>
				</select>
			</div>

			{#if !nfcDisabled}
				<div class="field">
					<label class="field-label" for="nfcPreset">Pin preset</label>
					<select
						id="nfcPreset"
						value={nfcPinsPreset}
						onchange={(e) => changeNfcPreset(Number(e.currentTarget.value))}
						class="select"
						disabled={loading}
					>
						{#if nfcPresets?.presets}
							{#each nfcPresets.presets as preset, i}
								{#if preset.type === nfcReaderType}
									<option value={i}>{preset.name}</option>
								{/if}
							{/each}
						{/if}
						<option value={255}>Custom</option>
					</select>
				</div>
			{/if}
		</div>

		{#if nfcDisabled}
			<p class="text-xs leading-relaxed text-muted">
				No NFC reader: no reader pins are claimed and nothing is polled.
			</p>
		{:else}
			<div class="grid {isI2cReader ? 'grid-cols-2' : 'grid-cols-2 sm:grid-cols-4'} gap-3">
				<div class="field">
					<label class="field-label" for="nfcSsPin">{pinLabels[0]}</label>
					<input id="nfcSsPin" type="number" disabled={nfcPinsPreset !== 255 || loading} bind:value={nfcGpioPins[0]} class="input" />
				</div>
				<div class="field">
					<label class="field-label" for="nfcSckPin">{pinLabels[1]}</label>
					<input id="nfcSckPin" type="number" disabled={nfcPinsPreset !== 255 || loading} bind:value={nfcGpioPins[1]} class="input" />
				</div>
				{#if !isI2cReader}
					<div class="field">
						<label class="field-label" for="nfcMisoPin">{pinLabels[2]}</label>
						<input id="nfcMisoPin" type="number" disabled={nfcPinsPreset !== 255 || loading} bind:value={nfcGpioPins[2]} class="input" />
					</div>
					<div class="field">
						<label class="field-label" for="nfcMosiPin">{pinLabels[3]}</label>
						<input id="nfcMosiPin" type="number" disabled={nfcPinsPreset !== 255 || loading} bind:value={nfcGpioPins[3]} class="input" />
					</div>
				{/if}
			</div>

			{#if isI2cReader}
				<p class="field-help">
					SDA and SCL only. M5Stack AtomS3 Lite Grove: SDA 2, SCL 1.
				</p>
			{/if}

			{#if nfcReaderType === 1}
				<div class="grid grid-cols-2 gap-3">
					<div class="field">
						<label class="field-label" for="nfcIrqPin">IRQ pin</label>
						<input id="nfcIrqPin" type="number" disabled={nfcPinsPreset !== 255 || loading} bind:value={nfcIrqPin} class="input" />
					</div>
					<div class="field">
						<label class="field-label" for="nfcVenPin">VEN pin</label>
						<input id="nfcVenPin" type="number" disabled={nfcPinsPreset !== 255 || loading} bind:value={nfcVenPin} class="input" />
					</div>
				</div>
			{/if}

			<label class="switch-row !border-0 !py-1">
				<div>
					<p class="switch-row-title">Fast NFC polling</p>
					<p class="switch-row-sub">Shortens the delay between poll cycles.</p>
				</div>
				<input type="checkbox" class="switch" bind:checked={nfcFastPollingEnabled} disabled={loading} />
			</label>
		{/if}
	</section>

	<!-- Ethernet Configuration -->
	<section class="space-y-4 border-t border-line pt-5">
		<h2 class="panel-title">Ethernet</h2>

		<label class="switch-row !border-0 !py-1">
			<div>
				<p class="switch-row-title">Enable Ethernet</p>
				<p class="switch-row-sub">Use a wired network interface.</p>
			</div>
			<input type="checkbox" class="switch" bind:checked={ethernetEnabled} disabled={loading} />
		</label>

		{#if ethernetEnabled}
			<div class="grid gap-4 sm:grid-cols-2">
				<div class="field">
					<label class="field-label" for="ethPreset">Board preset</label>
					<select
						id="ethPreset"
						value={ethActivePreset}
						onchange={(e) => changeEthPreset(Number(e.currentTarget.value))}
						class="select"
						disabled={loading}
					>
						{#if ethConfig?.boardPresets}
							{#each ethConfig.boardPresets as preset, i}
								<option value={i}>{preset.name}</option>
							{/each}
						{/if}
						<option value={255}>Custom</option>
					</select>
				</div>

				<div class="field">
					<label class="field-label" for="ethPhyType">PHY type</label>
					<select id="ethPhyType" bind:value={ethPhyType} disabled={ethActivePreset !== 255 || loading} class="select">
						{#if ethConfig?.supportedChips}
							{#each ethConfig.supportedChips as chip}
								<option value={chip.phy_type}>{chip.name}</option>
							{/each}
						{/if}
					</select>
				</div>
			</div>

			<details class="disclosure" open={ethActivePreset === 255}>
				<summary>{currentEthChip()?.emac ? 'RMII pin configuration' : 'SPI pin configuration'}</summary>
				<div class="disclosure-body">
					{#if currentEthChip()?.emac}
						<div class="grid grid-cols-2 gap-3 md:grid-cols-3">
							<div class="field"><label class="field-label" for="ethPhyAddr">PHY address</label><input id="ethPhyAddr" type="number" bind:value={ethRmiiConfig[0]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field"><label class="field-label" for="ethPinMdc">MDC pin</label><input id="ethPinMdc" type="number" bind:value={ethRmiiConfig[1]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field"><label class="field-label" for="ethPinMdio">MDIO pin</label><input id="ethPinMdio" type="number" bind:value={ethRmiiConfig[2]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field"><label class="field-label" for="ethPinPower">Power pin</label><input id="ethPinPower" type="number" bind:value={ethRmiiConfig[3]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field">
								<label class="field-label" for="ethRmiiClock">RMII clock</label>
								<select id="ethRmiiClock" bind:value={ethRmiiConfig[4]} disabled={ethActivePreset !== 255 || loading} class="select">
									<option value={0}>GPIO0_IN</option>
									<option value={1}>GPIO0_OUT</option>
									<option value={2}>GPIO16_OUT</option>
									<option value={3}>GPIO17_OUT</option>
								</select>
							</div>
						</div>
					{:else}
						<div class="grid grid-cols-2 gap-3 md:grid-cols-4">
							<div class="field">
								<label class="field-label" for="ethSpiBus">SPI bus</label>
								<select id="ethSpiBus" bind:value={ethSpiBus} disabled={ethActivePreset !== 255 || loading || ethConfig?.numSpiBuses === 1} class="select">
									<option value={1}>SPI2</option>
									{#if ethConfig?.numSpiBuses === 2}<option value={2}>SPI3</option>{/if}
								</select>
							</div>
							<div class="field"><label class="field-label" for="ethSpiFreq">Frequency (MHz)</label><input id="ethSpiFreq" type="number" bind:value={ethSpiConfig[0]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field"><label class="field-label" for="ethCsPin">CS pin</label><input id="ethCsPin" type="number" bind:value={ethSpiConfig[1]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field"><label class="field-label" for="ethIrqPin">IRQ pin</label><input id="ethIrqPin" type="number" bind:value={ethSpiConfig[2]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field"><label class="field-label" for="ethRstPin">RST pin</label><input id="ethRstPin" type="number" bind:value={ethSpiConfig[3]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field"><label class="field-label" for="ethSckPin">SCK pin</label><input id="ethSckPin" type="number" bind:value={ethSpiConfig[4]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field"><label class="field-label" for="ethMisoPin">MISO pin</label><input id="ethMisoPin" type="number" bind:value={ethSpiConfig[5]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
							<div class="field"><label class="field-label" for="ethMosiPin">MOSI pin</label><input id="ethMosiPin" type="number" bind:value={ethSpiConfig[6]} disabled={ethActivePreset !== 255 || loading} class="input" /></div>
						</div>
					{/if}
				</div>
			</details>
		{/if}
	</section>
</div>
