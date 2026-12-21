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

	// Reader type 2 (ST25R3916) is I2C: it uses only the first two pin slots,
	// as SDA and SCL. Showing them as SS/SCK/MISO/MOSI is not just cosmetic --
	// it invites setting MISO/MOSI to real GPIOs that the firmware will never
	// claim, and makes a correct I2C config look wrong.
	const isI2cReader = $derived(nfcReaderType === 2);
	// Reader type 3 means the board has no NFC hardware: no pins to configure, no
	// presets, and no reader to be "connected" or not.
	const nfcDisabled = $derived(nfcReaderType === 3);
	const pinLabels = $derived(
		isI2cReader ? ['SDA Pin', 'SCL Pin', '', ''] : ['SS Pin', 'SCK Pin', 'MISO Pin', 'MOSI Pin']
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

<div class="space-y-4">
	{#if ethernetEnabled && !currentEthChip()?.emac}
		<SpiEthernetNote spiNumBuses={ethConfig?.numSpiBuses ?? 1} selectedBus={ethSpiBus} />
	{/if}

	<!-- GPIO Allocation -->
	<div class="subpanel">
		<h2 class="panel-title text-sm">GPIO Allocation</h2>
		<label class="mt-3 flex cursor-pointer items-center justify-between gap-3 rounded-lg border border-warn/30 bg-warnsoft px-3 py-2.5">
			<div>
				<p class="text-sm font-medium">Override strapping pins restriction</p>
				<p class="text-xs text-muted">
					Caution: using a strapping pin can disrupt normal boot or operation if not handled with care.
				</p>
			</div>
			<input
				type="checkbox"
				class="switch"
				bind:checked={overrideStrappingRestriction}
				disabled={loading}
			/>
		</label>
	</div>

	<!-- NFC Reader -->
	<div class="subpanel space-y-3">
		<div class="flex items-center justify-between gap-2">
			<h2 class="panel-title text-sm">NFC Reader</h2>
			{#if !isCaptivePortal && !nfcDisabled}
				<div class="flex items-center gap-2" role="status">
					{#if nfcConnected === undefined}
						<span class="size-2.5 rounded-full bg-base-300"></span>
						<span class="text-xs font-medium text-muted">Checking…</span>
					{:else if nfcConnected}
						<span class="relative flex h-2.5 w-2.5">
							<span class="absolute inline-flex h-full w-full animate-ping rounded-full bg-ok opacity-60"></span>
							<span class="relative inline-flex h-2.5 w-2.5 rounded-full bg-ok"></span>
						</span>
						<span class="text-xs font-medium text-ok">Connected</span>
					{:else}
						<span class="size-2.5 rounded-full bg-bad"></span>
						<span class="text-xs font-medium text-bad">Disconnected</span>
					{/if}
				</div>
			{/if}
		</div>

		<div class="field">
			<label class="field-label" for="nfcReaderType">Reader Type</label>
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

		{#if nfcDisabled}
			<p class="text-xs leading-relaxed text-muted">
				No NFC reader: no reader pins are claimed and nothing is polled. The
				lock is operated from the Apple Home app and its state comes from the
				lock itself.
			</p>
		{:else}
			<div class="field">
				<label class="field-label" for="nfcPreset">Preset</label>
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

			<div class="grid {isI2cReader ? 'grid-cols-2' : 'grid-cols-2 sm:grid-cols-4'} gap-2">
				<div class="field">
					<label class="field-label" for="nfcSsPin">{pinLabels[0]}</label>
					<input
						id="nfcSsPin"
						type="number"
						disabled={nfcPinsPreset !== 255 || loading}
						bind:value={nfcGpioPins[0]}
						class="input"
					/>
				</div>
				<div class="field">
					<label class="field-label" for="nfcSckPin">{pinLabels[1]}</label>
					<input
						id="nfcSckPin"
						type="number"
						disabled={nfcPinsPreset !== 255 || loading}
						bind:value={nfcGpioPins[1]}
						class="input"
					/>
				</div>
				{#if !isI2cReader}
					<div class="field">
						<label class="field-label" for="nfcMisoPin">{pinLabels[2]}</label>
						<input
							id="nfcMisoPin"
							type="number"
							disabled={nfcPinsPreset !== 255 || loading}
							bind:value={nfcGpioPins[2]}
							class="input"
						/>
					</div>
					<div class="field">
						<label class="field-label" for="nfcMosiPin">{pinLabels[3]}</label>
						<input
							id="nfcMosiPin"
							type="number"
							disabled={nfcPinsPreset !== 255 || loading}
							bind:value={nfcGpioPins[3]}
							class="input"
						/>
					</div>
				{/if}
			</div>

			{#if isI2cReader}
				<p class="text-xs leading-relaxed text-muted">
					I2C reader: only SDA and SCL are used. On an M5Stack AtomS3 Lite Grove
					port that is SDA&nbsp;=&nbsp;2, SCL&nbsp;=&nbsp;1.
				</p>
			{/if}
		{/if}

		{#if nfcReaderType === 1}
			<div class="grid grid-cols-2 gap-2">
				<div class="field">
					<label class="field-label" for="nfcIrqPin">IRQ Pin</label>
					<input
						id="nfcIrqPin"
						type="number"
						disabled={nfcPinsPreset !== 255 || loading}
						bind:value={nfcIrqPin}
						class="input"
					/>
				</div>
				<div class="field">
					<label class="field-label" for="nfcVenPin">VEN Pin</label>
					<input
						id="nfcVenPin"
						type="number"
						disabled={nfcPinsPreset !== 255 || loading}
						bind:value={nfcVenPin}
						class="input"
					/>
				</div>
			</div>
		{/if}

		{#if !nfcDisabled}
			<label class="switch-row bg-base-200">
				<div>
					<p class="switch-row-title">Fast NFC Polling</p>
					<p class="switch-row-sub">Reduces the delay between poll cycles for quicker tag detection.</p>
				</div>
				<input
					type="checkbox"
					class="switch"
					bind:checked={nfcFastPollingEnabled}
					disabled={loading}
				/>
			</label>
		{/if}
	</div>

	<!-- Ethernet Configuration -->
	<div class="subpanel space-y-3">
		<h2 class="panel-title text-sm">Ethernet Configuration</h2>

		<label class="switch-row bg-base-200">
			<div>
				<p class="switch-row-title">Enable Ethernet</p>
				<p class="switch-row-sub">Use wired Ethernet instead of Wi-Fi</p>
			</div>
			<input
				type="checkbox"
				class="switch"
				bind:checked={ethernetEnabled}
				disabled={loading}
			/>
		</label>

		{#if ethernetEnabled}
			<div class="field">
				<label class="field-label" for="ethPreset">Board Preset</label>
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
				<label class="field-label" for="ethPhyType">PHY Type</label>
				<select
					id="ethPhyType"
					bind:value={ethPhyType}
					disabled={ethActivePreset !== 255 || loading}
					class="select"
				>
					{#if ethConfig?.supportedChips}
						{#each ethConfig.supportedChips as chip}
							<option value={chip.phy_type}>{chip.name}</option>
						{/each}
					{/if}
				</select>
			</div>

			{#if currentEthChip()?.emac}
				<div class="rounded-lg border border-line bg-base-200 p-3">
					<h3 class="mb-2 text-xs font-semibold text-muted">RMII Configuration</h3>
					<div class="grid grid-cols-2 gap-2 md:grid-cols-3">
						<div class="field">
							<label class="field-label" for="ethPhyAddr">PHY Address</label>
							<input
								id="ethPhyAddr"
								type="number"
								bind:value={ethRmiiConfig[0]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethPinMdc">Pin MDC</label>
							<input
								id="ethPinMdc"
								type="number"
								bind:value={ethRmiiConfig[1]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethPinMdio">Pin MDIO</label>
							<input
								id="ethPinMdio"
								type="number"
								bind:value={ethRmiiConfig[2]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethPinPower">Pin Power</label>
							<input
								id="ethPinPower"
								type="number"
								bind:value={ethRmiiConfig[3]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethRmiiClock">RMII Clock</label>
							<select
								id="ethRmiiClock"
								bind:value={ethRmiiConfig[4]}
								disabled={ethActivePreset !== 255 || loading}
								class="select"
							>
								<option value={0}>GPIO0_IN</option>
								<option value={1}>GPIO0_OUT</option>
								<option value={2}>GPIO16_OUT</option>
								<option value={3}>GPIO17_OUT</option>
							</select>
						</div>
					</div>
				</div>
			{:else}
				<div class="rounded-lg border border-line bg-base-200 p-3">
					<h3 class="mb-2 text-xs font-semibold text-muted">SPI Configuration</h3>
					<div class="grid grid-cols-2 gap-2 md:grid-cols-4">
						<div class="field">
							<label class="field-label" for="ethSpiBus">SPI Bus</label>
							<select
								id="ethSpiBus"
								bind:value={ethSpiBus}
								disabled={ethActivePreset !== 255 || loading || ethConfig?.numSpiBuses === 1}
								class="select"
							>
								<option value={1}>SPI2</option>
								{#if ethConfig?.numSpiBuses === 2}
									<option value={2}>SPI3</option>
								{/if}
							</select>
						</div>
						<div class="field">
							<label class="field-label" for="ethSpiFreq">Freq (MHz)</label>
							<input
								id="ethSpiFreq"
								type="number"
								bind:value={ethSpiConfig[0]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethCsPin">CS Pin</label>
							<input
								id="ethCsPin"
								type="number"
								bind:value={ethSpiConfig[1]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethIrqPin">IRQ Pin</label>
							<input
								id="ethIrqPin"
								type="number"
								bind:value={ethSpiConfig[2]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethRstPin">RST Pin</label>
							<input
								id="ethRstPin"
								type="number"
								bind:value={ethSpiConfig[3]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethSckPin">SCK Pin</label>
							<input
								id="ethSckPin"
								type="number"
								bind:value={ethSpiConfig[4]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethMisoPin">MISO Pin</label>
							<input
								id="ethMisoPin"
								type="number"
								bind:value={ethSpiConfig[5]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="ethMosiPin">MOSI Pin</label>
							<input
								id="ethMosiPin"
								type="number"
								bind:value={ethSpiConfig[6]}
								disabled={ethActivePreset !== 255 || loading}
								class="input"
							/>
						</div>
					</div>
				</div>
			{/if}
		{/if}
	</div>
</div>
