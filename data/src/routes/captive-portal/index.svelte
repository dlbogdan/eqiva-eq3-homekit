<script lang="ts">
	import { onMount } from 'svelte';
	import { route } from 'sv-router/generated';
	import qrcode from 'qrcode-generator';
	import { saveCaptivePortalConfig, scanWiFi } from '$lib/services/api';
	import type { CaptivePortalConfig, WiFiNetwork, EthConfig, NfcGpioPinsPreset } from '$lib/types/api';
	import HardwareConfig from '$lib/components/HardwareConfig.svelte';
	import SetupContinue from '$lib/components/SetupContinue.svelte';
    import { diff } from '$lib/utils/objDiff';

	const colorOptions = [
		{ value: 0, label: 'Tan', class: 'bg-[#ddd5cc] text-[#3E2723]' },
		{ value: 1, label: 'Gold', class: 'bg-[#e6d1a8] text-[#3E2723]' },
		{ value: 2, label: 'Silver', class: 'bg-[#cecece] text-[#212121]' },
		{ value: 3, label: 'Black', class: 'bg-[#2a2a2a] text-white' },
	];

	let config_initial = $state<CaptivePortalConfig>(route.meta.captivePortalData?.config ?? {
		wifiSsid: '',
		wifiPassword: '',
		setupCode: '46637726',
		hk_key_color: 0,
		nfcPinsPreset: 0,
		nfcGpioPins: [5, 18, 19, 23],
		nfcReaderType: 0,
		nfcIrqPin: -1,
		nfcVenPin: -1,
		ethernetEnabled: false,
		ethActivePreset: 255,
		ethPhyType: 0,
		ethSpiBus: 1,
		ethRmiiConfig: [0, -1, -1, -1, 0],
		ethSpiConfig: [20, -1, -1, -1, -1, -1, -1],
    overrideStrappingRestriction: false,
    nfcFastPollingEnabled: false,
    accessPointPassword: ""
	});
	// svelte-ignore state_referenced_locally
	let config = $state<CaptivePortalConfig>($state.snapshot(config_initial));
	let loading = $state(false);

	// The board's address on the home network, after a successful save. It travels
	// in the URL because the page reloads itself exactly once after saving - see
	// handleSubmit() - and a reload loses everything held in state.
	const handoff =
		typeof window === 'undefined' ? null : new URLSearchParams(window.location.search);
	let acquiredIP = $state(
		handoff?.get('joined') === '1' ? (handoff.get('ip') ?? '') : ''
	);
	// The address this page was served from while the access point was up, sent by the
	// board in the save answer and carried through the reload. Absolute because the
	// page sits inside iOS's captive window, whose document host is Apple's: anything
	// relative there copies out as a link to captive.apple.com (measured 2026-12-02).
	let apHost = $state(
		handoff?.get('joined') === '1' ? (handoff.get('ap') ?? '') : ''
	);
	// Both deliberately read the value from the URL once: they say whether this page
	// load is the one that follows a successful save, which cannot change later.
	// svelte-ignore state_referenced_locally
	let saved = $state(acquiredIP !== '' && acquiredIP !== '0.0.0.0');
	const continuingToSetup = handoff?.get('continue') === '1';
	// Whoever served this page. The access point's address while the board is in
	// configuration mode, the board's own LAN address afterwards; hard-coding
	// 192.168.4.1 would be a lie the moment the board has joined a network.
	const boardHost = typeof window === 'undefined' ? '' : window.location.host;
	let error = $state<string | null>(route.meta.captivePortalData?.error ?? null);
	let networks = $state<WiFiNetwork[]>([]);
	let scanning = $state(false);
	let showNetworkList = $state(false);
	let activeTab = $state<'wifi' | 'hardware' | 'network'>('wifi');
	// svelte-ignore state_referenced_locally
	let saveMessage = $state(saved ? 'Configuration saved successfully.' : '');

	// The link goes to the access point's address, and that is forced: the board does
	// not forward between its two interfaces (CONFIG_LWIP_IP_FORWARD is unset), so while
	// the phone is still associated with the setup access point the home-network address
	// is unreachable from it - confirmed twice, the blank "waiting to respond" page on
	// 2026-12-02 and, at the door on 2026-12-03, a continue link to `http://<board-ip>/`
	// that no phone on the access point could open. So the page that ends the visit is
	// reached over the access point, and it hands the browser to the home-network
	// address only after the access point is gone and the phone has roamed.
	const apOrigin = $derived(apHost && (apHost.startsWith('http://') ? apHost : `http://${apHost}`));
	const continueUrl = $derived(apOrigin ? `${apOrigin}/captive-portal?continue=1` : '');
	let continueError = $state('');
	// Where the setup continues: the board's address on the home network, taken from the
	// board's own answer to the finish request rather than from anything in the URL. The
	// link that opens this page is the access point's address and deliberately carries no
	// address of its own: the access point's answer names the lease it holds at that
	// moment, which is the one address that still exists after the access point closes
	// (measured at the door, 2026-12-03: a page that decided from the URL alone told the
	// person "your network did not give the board an address" while the board held
	// 10.9.30.144 and closed its access point half a second later).
	let boardUrl = $state('');
	const readyUrl = $derived(boardUrl
		? `${boardUrl.endsWith('/') ? boardUrl : boardUrl + '/'}setup/ready`
		: '');

	onMount(() => {
		if (!continuingToSetup) return;
		// This page is the proof the hand-off landed: it is open in the browser. So the
		// access point has nothing left to do, whether or not a lock is registered - the
		// board serves the lock page and every other setting on its home-network address.
		// The request is relative, and this page is only reachable over the access point
		// while the phone is on it, which is exactly the origin the board requires
		// before it closes that network.
		void fetch('/setup/finish', { method: 'POST' })
			.then(async (response) => {
				const result = await response.json().catch(() => ({}));
				if (!response.ok) {
					throw new Error(result.error ?? 'The board refused to finish the setup.');
				}
				if (!result.boardUrl) {
					throw new Error('The board did not say where to continue.');
				}
				boardUrl = result.boardUrl;
			})
			.catch((err) => {
				continueError = err instanceof Error ? err.message : 'The board refused to finish the setup.';
			});
	});

	// Derived values for NFC/Ethernet presets
	let nfcPresets : NfcGpioPinsPreset = $derived(route.meta.captivePortalData?.nfcPresets ?? { presets: [] });
	let ethConfig : EthConfig = $derived(route.meta.captivePortalData?.ethConfig ?? { boardPresets: [], supportedChips: [], numSpiBuses: 1, ethEnabled: false });

	function validateSetupCode(code: string): boolean {
		return /^\d{8}$/.test(code);
	}

	function validateForm(): string | null {
		// WiFi is only required if Ethernet is not enabled
		if (!config.ethernetEnabled) {
			if (!config.wifiSsid || config.wifiSsid.length === 0) {
				return 'WiFi SSID is required (or enable Ethernet)';
			}
			if (config.wifiSsid.length > 32) {
				return 'WiFi SSID must be 32 characters or less';
			}
			if (config.wifiPassword.length > 64) {
				return 'WiFi password must be 64 characters or less';
			}
		} else {
			// If WiFi is provided even with Ethernet, validate it
			if (config.wifiSsid && config.wifiSsid.length > 0) {
				if (config.wifiSsid.length > 32) {
					return 'WiFi SSID must be 32 characters or less';
				}
				if (config.wifiPassword.length > 64) {
					return 'WiFi password must be 64 characters or less';
				}
			}
		}
		if (!validateSetupCode(config.setupCode)) {
			return 'HomeKit Setup Code must be exactly 8 digits';
		}
		return null;
	}

	function handleNfcPresetChange(preset: number) {
		config.nfcPinsPreset = preset;
		if (preset !== 255 && nfcPresets) {
			const presetData = nfcPresets.presets[preset];
			if (presetData) {
				config.nfcGpioPins = [presetData.gpioPins[0], presetData.gpioPins[1], presetData.gpioPins[2], presetData.gpioPins[3]];
				// IRQ/VEN are only meaningful for the PN7161 reader
				if (presetData.type === 1) {
					config.nfcIrqPin = presetData.irqPin;
					config.nfcVenPin = presetData.venPin;
				}
			}
		}
	}

	function handleEthPresetChange(preset: number) {
		config.ethActivePreset = preset;
		if (preset !== 255 && ethConfig?.boardPresets) {
			const presetData = ethConfig.boardPresets[preset];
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
						presetData.spi_conf.pin_mosi,
					];
					config.ethRmiiConfig = config.ethRmiiConfig || [0, -1, -1, -1, 0];
				}
				if (presetData.rmii_conf) {
					config.ethRmiiConfig = [
						presetData.rmii_conf.phy_addr,
						presetData.rmii_conf.pin_mcd,
						presetData.rmii_conf.pin_mdio,
						presetData.rmii_conf.pin_power,
						presetData.rmii_conf.pin_rmii_clock,
					];
					config.ethSpiConfig = config.ethSpiConfig || [20, -1, -1, -1, -1, -1, -1];
				}
			}
		}
	}

	// Watch ethActivePreset changes and apply preset config
	$effect(() => {
		const preset = config.ethActivePreset;
		if (preset !== undefined) {
			handleEthPresetChange(preset);
		}
	});

	// Watch nfcPinsPreset changes and apply/restore pins
	$effect(() => {
		const preset = config.nfcPinsPreset;
		if (preset !== undefined) {
			handleNfcPresetChange(preset);
		}
	});

	// Watch nfcReaderType and reset preset to custom (255)
	// svelte-ignore state_referenced_locally
	let prevNfcReaderType = $state(config?.nfcReaderType);
	$effect(() => {
		const current = config.nfcReaderType;
		if (current !== prevNfcReaderType) {
			prevNfcReaderType = current;
			config.nfcPinsPreset = 255;
		}
	});

	async function handleScan() {
		scanning = true;
		error = null;
		try {
			const result = await scanWiFi();
			if (result.success) {
				networks = result.data ?? [];
				showNetworkList = true;
			} else {
				error = 'error' in result ? result.error : 'Failed to scan WiFi networks';
			}
		} catch (err) {
			error = err instanceof Error ? err.message : 'Failed to scan WiFi networks';
		} finally {
			scanning = false;
		}
	}

	function selectNetwork(ssid: string) {
		config.wifiSsid = ssid;
		showNetworkList = false;
	}

	async function handleSubmit(e: Event) {
		e.preventDefault();
		error = null;

		const validationError = validateForm();
		if (validationError) {
			error = validationError;
			return;
		}

		loading = true;
		try {

			let payload = diff(config_initial, config);
			if (config.nfcReaderType !== 1) {
				delete payload.nfcIrqPin;
				delete payload.nfcVenPin;
			}

			const result = await saveCaptivePortalConfig(payload);
			if (result.success) {
				acquiredIP = result.data.ip_addr;
				// Carried through the reload for the same reason as acquiredIP: the link
				// has to be an absolute one, and after a reload nothing is left of state.
				apHost = result.data.ap_url ?? '';
				saveMessage = result.message;
				saved = true;
				// Reload this page, on the same origin, carrying the board's new address
				// along: the reload is what makes iOS send its connectivity probe again,
				// and the probe being answered as connected is what lets the link below
				// leave the captive window for Safari. The address itself has to ride in
				// the URL because a reload loses everything held in state.
				if (acquiredIP && acquiredIP !== '0.0.0.0') {
					const query = new URLSearchParams({
						joined: '1',
						ip: acquiredIP,
						ap: result.data.ap_url ?? '',
					});
					const next = `${window.location.pathname}?${query}`;
					setTimeout(() => window.location.replace(next), 300);
				}
			} else {
				error = result.error || 'Failed to save configuration';
			}
		} catch (err) {
			error = err instanceof Error ? err.message : 'An unexpected error occurred';
		} finally {
			loading = false;
		}
	}
</script>

<div class="card bg-base-200 shadow-xl border border-base-300">
	<div class="card-body">
		{#if continuingToSetup}
			<h2 class="card-title">Wi-Fi setup complete.</h2>
			{#if boardUrl}
				<p class="text-sm text-base-content/70">
					The board closed its access point and is restarting on your network.
					Your phone goes back to your own Wi-Fi.
				</p>
				<SetupContinue {boardUrl} {readyUrl} />
			{:else if continueError}
				<p role="alert">{continueError}</p>
				<a class="link link-primary" href="?continue=1">Try again</a>
				<p class="text-sm text-base-content/60">
					The board kept its access point up, so everything is still here:
					<a class="link" href="/eqiva">register the lock</a> or set anything
					else on this page.
				</p>
			{:else}
				<p role="status">Asking the board to finish the setup&hellip;</p>
			{/if}
		{:else if saved && continueUrl}
			<h2 class="card-title">Wi-Fi setup complete.</h2>
			<p class="text-sm text-base-content/70">
				The board is on your network at <span class="font-mono select-all">http://{acquiredIP}/</span>.
				{saveMessage}
			</p>
			<a class="link link-primary" href={continueUrl}>Continue to main setup</a>
			<p class="text-sm text-base-content/60">
				Open it in <span class="font-semibold">Safari</span>. Registering a lock needs
				the phone camera, which this window cannot open.
			</p>
		{:else if saved}
			<h2 class="card-title">Configuration saved.</h2>
			<p>{saveMessage}</p>
			<!-- No address, so there is nothing to be handed to: the board keeps its
			     access point up rather than leaving the person with neither. -->
			<p class="text-sm">
				Your network did not give the board an address, so it is still reachable at
				<a class="link font-mono" href="/eqiva">{boardHost}/eqiva</a>. Check the
				network name and password, then try again.
			</p>
		{:else}
			<h2 class="card-title text-2xl justify-center mb-2">Configure Your Device</h2>
			<p class="text-base-content/70 text-center mb-4">
				Enter your WiFi credentials and device settings to get started.
			</p>
			<!-- Wi-Fi only, on purpose. Pairing needs the phone's camera, and iOS
			     presents this page inside a Captive Network Assistant window that
			     cannot open a camera sheet - pressing "Scan Key Card" here closed the
			     window and dropped the phone back to the home access point. Safari on
			     the same network can, and the board now serves /eqiva there instead of
			     answering every other path with a 302 to this page. -->
			<p class="text-sm text-base-content/70 mb-6 text-center">
				To pair or forget a lock instead, open this in <span class="font-semibold">Safari</span>:<br />
				<a class="link font-mono" href="/eqiva">{boardHost}/eqiva</a>
			</p>
			<form onsubmit={handleSubmit} class="space-y-4">
				<!-- Tabs -->
				<div class="flex bg-base-300 p-1 rounded-xl gap-1 mb-4">
					<button
						type="button"
						class="flex-1 tab flex-col py-2 rounded-lg transition-colors {activeTab === 'wifi' ? 'bg-base-100 text-primary font-medium shadow-sm' : 'text-base-content/60 hover:bg-base-200'}"
						onclick={() => activeTab = 'wifi'}
					>
						<svg xmlns="http://www.w3.org/2000/svg" class="h-4 w-4" fill="none" viewBox="0 0 24 24" stroke="currentColor" stroke-width="2">
							<path stroke-linecap="round" stroke-linejoin="round" d="M8.111 16.404a5.5 5.5 0 017.778 0M12 20h.01m-7.08-7.071c3.904-3.905 10.236-3.905 14.141 0M1.394 9.393c5.857-5.857 15.355-5.857 21.213 0" />
						</svg>
						<span class="text-[10px] sm:text-xs mt-0.5">WiFi & HomeKit</span>
					</button>
					<button
						type="button"
						class="flex-1 tab flex-col py-2 rounded-lg transition-colors {activeTab === 'hardware' ? 'bg-base-100 text-primary font-medium shadow-sm' : 'text-base-content/60 hover:bg-base-200'}"
						onclick={() => activeTab = 'hardware'}
					>
						<svg xmlns="http://www.w3.org/2000/svg" class="h-4 w-4" fill="none" viewBox="0 0 24 24" stroke="currentColor" stroke-width="2">
							<rect x="7" y="7" width="10" height="10" rx="1"/>
							<path d="M9 7V5" stroke-linecap="round"/>
							<path d="M12 7V5" stroke-linecap="round"/>
							<path d="M15 7V5" stroke-linecap="round"/>
							<path d="M9 19v-2" stroke-linecap="round"/>
							<path d="M12 19v-2" stroke-linecap="round"/>
							<path d="M15 19v-2" stroke-linecap="round"/>
							<path d="M7 9H5" stroke-linecap="round"/>
							<path d="M7 12H5" stroke-linecap="round"/>
							<path d="M7 15H5" stroke-linecap="round"/>
							<path d="M19 9h-2" stroke-linecap="round"/>
							<path d="M19 12h-2" stroke-linecap="round"/>
							<path d="M19 15h-2" stroke-linecap="round"/>
						</svg>
						<span class="text-[10px] sm:text-xs mt-0.5">Hardware</span>
					</button>
				</div>

				<!-- WiFi Tab -->
				{#if activeTab === 'wifi'}
				<div class="space-y-4">
					<!-- WiFi SSID -->
					<div class="form-control">
						<label class="label" for="wifiSsid">
							<span class="label-text font-medium">WiFi Network Name (SSID)</span>
						</label>
						<div class="flex gap-2">
							<input
								type="text"
								id="wifiSsid"
								bind:value={config.wifiSsid}
								placeholder="Enter or select your WiFi name"
								class="input input-bordered flex-1"
								maxlength="32"
								disabled={loading}
							/>
							<button
								type="button"
								class="btn btn-outline btn-square"
								onclick={handleScan}
								disabled={scanning || loading}
								title="Scan for networks"
							>
								{#if scanning}
									<span class="loading loading-spinner loading-sm"></span>
								{:else}
									<svg xmlns="http://www.w3.org/2000/svg" class="h-5 w-5" fill="none" viewBox="0 0 24 24" stroke="currentColor">
										<path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M21 21l-6-6m2-5a7 7 0 11-14 0 7 7 0 0114 0z" />
									</svg>
								{/if}
							</button>
						</div>
						{#if showNetworkList && networks.length > 0}
							<div class="mt-2 border border-base-300 rounded-lg overflow-hidden max-h-48 overflow-y-auto bg-base-100">
								<div class="px-3 py-2 bg-base-200 text-xs font-medium text-base-content/70 border-b border-base-300">
									Found {networks.length} network{networks.length === 1 ? '' : 's'} - Click to select
								</div>
								{#each networks as network (network.ssid)}
									<button
										type="button"
										class="w-full text-left px-3 py-2 hover:bg-base-200 flex items-center justify-between gap-2"
										onclick={() => selectNetwork(network.ssid)}
									>
										<div class="flex items-center gap-2 min-w-0">
											<svg xmlns="http://www.w3.org/2000/svg" class="h-4 w-4 shrink-0" fill="none" viewBox="0 0 24 24" stroke="currentColor">
												<path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M8.111 16.404a5.5 5.5 0 017.778 0M12 20h.01m-7.08-7.071c3.904-3.905 10.236-3.905 14.141 0M1.394 9.393c5.857-5.857 15.355-5.857 21.213 0" />
											</svg>
											<span class="truncate">{network.ssid}</span>
											{#if network.auth === 'OPEN'}
												<span class="badge badge-sm badge-ghost">Open</span>
											{/if}
										</div>
										<div class="flex items-center gap-1 shrink-0 text-xs text-base-content/60">
											{#if network.rssi > -50}
												<span class="text-success">●●●●</span>
											{:else if network.rssi > -60}
												<span class="text-success">●●●</span><span class="text-base-300">●</span>
											{:else if network.rssi > -70}
												<span class="text-warning">●●</span><span class="text-base-300">●●</span>
											{:else}
												<span class="text-error">●</span><span class="text-base-300">●●●</span>
											{/if}
											<span class="text-xs">{network.rssi}dBm</span>
										</div>
									</button>
								{/each}
								<button
									type="button"
									class="w-full text-center px-3 py-2 text-sm text-base-content/60 hover:bg-base-200 border-t border-base-300"
									onclick={() => showNetworkList = false}
								>
									Close list
								</button>
							</div>
						{:else if showNetworkList && networks.length === 0}
							<div class="mt-2 alert alert-warning alert-sm">
								<svg xmlns="http://www.w3.org/2000/svg" class="h-4 w-4 shrink-0 stroke-current" fill="none" viewBox="0 0 24 24">
									<path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M12 9v2m0 4h.01m-6.938 4h13.856c1.54 0 2.502-1.667 1.732-3L13.732 4c-.77-1.333-2.694-1.333-3.464 0L3.34 16c-.77 1.333.192 3 1.732 3z" />
								</svg>
								<span>No networks found</span>
							</div>
						{/if}
					</div>

					<!-- WiFi Password -->
					<div class="form-control">
						<label class="label" for="wifiPassword">
							<span class="label-text font-medium">WiFi Password</span>
						</label>
						<input
							type="password"
							id="wifiPassword"
							bind:value={config.wifiPassword}
							placeholder="Enter your WiFi password"
							class="input input-bordered w-full"
							maxlength="64"
							disabled={loading}
						/>
					</div>

					<div class="form-control">
						<label class="label" for="accessPointPassword">
							<span class="label-text font-medium">AP New Password</span>
						</label>
						<input
							type="password"
							id="accessPointPassword"
							bind:value={config.accessPointPassword}
							placeholder="Enter new AP password (optional)"
							class="input input-bordered w-full"
							maxlength="64"
							disabled={loading}
						/>
					</div>

					<!-- HomeKit Setup Code -->
					<div class="form-control">
						<label class="label" for="setupCode">
							<span class="label-text font-medium">HomeKit Setup Code</span>
						</label>
						<input
							type="text"
							id="setupCode"
							bind:value={config.setupCode}
							placeholder="8-digit code"
							class="input input-bordered w-full font-mono tracking-wider"
							maxlength="8"
							disabled={loading}
						/>
						<div class="label">
							<span class="label-text-alt text-base-content/60">Exactly 8 digits required</span>
						</div>
					</div>

					<!-- HomeKey Color -->
					<div class="form-control">
						<label class="label" for="hkColor">
							<span class="label-text font-medium">HomeKey Finish Color</span>
						</label>
						<input type="hidden" id="hkColor" value={config.hk_key_color} />
						<div class="grid grid-cols-2 gap-2">
							{#each colorOptions as color}
								<button
									type="button"
									class="btn {config.hk_key_color === color.value ? 'border-transparent ring-3 ring-primary' : ''} {color.class}"
									onclick={() => config.hk_key_color = color.value}
									disabled={loading}
								>
									{color.label}
								</button>
							{/each}
						</div>
					</div>
				</div>
				{/if}

				<!-- Hardware Tab -->
				{#if activeTab === 'hardware'}
					<div class="space-y-4">
						<div>
							<h3 class="text-sm font-semibold">Hardware Configuration</h3>
							<p class="text-xs text-base-content/60">Configure GPIO pins for NFC reader and optional Ethernet connectivity.</p>
						</div>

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
							ethConfig={ethConfig}
							loading={loading}
              bind:nfcFastPollingEnabled={config.nfcFastPollingEnabled}
              bind:overrideStrappingRestriction={config.overrideStrappingRestriction}
						/>
					</div>
				{/if}

			<!-- Error Message -->
				{#if error}
					<div class="alert alert-error">
						<svg xmlns="http://www.w3.org/2000/svg" class="h-6 w-6 shrink-0 stroke-current" fill="none" viewBox="0 0 24 24">
							<path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M10 14l2-2m0 0l2-2m-2 2l-2-2m2 2l2 2m7-2a9 9 0 11-18 0 9 9 0 0118 0z" />
						</svg>
						<span>{error}</span>
					</div>
				{/if}

				<!-- Submit Button -->
				<button
					type="submit"
					class="btn btn-primary w-full"
					disabled={loading || saved}
				>
					{#if loading}
						<span class="loading loading-spinner loading-sm"></span>
						Attempting connection...
					{:else if saved}
						<svg xmlns="http://www.w3.org/2000/svg" class="h-5 w-5" viewBox="0 0 20 20" fill="currentColor">
							<path fill-rule="evenodd" d="M16.707 5.293a1 1 0 010 1.414l-8 8a1 1 0 01-1.414 0l-4-4a1 1 0 011.414-1.414L8 12.586l7.293-7.293a1 1 0 011.414 0z" clip-rule="evenodd" />
						</svg>
						Connected! Rebooting...
					{:else}
						Connect & Save
					{/if}
				</button>
			</form>
		{/if}
	</div>
</div>

<!-- Deliberately no lock pairing on this page. iOS presents a captive network
     inside its Captive Network Assistant, and that window is not a browser: on
     the bench (2026-12-02) pressing "Scan Key Card" here closed the assistant and
     the phone went straight back to the home access point, so the photo never
     reached the page. Doing the same thing in Safari, on the same access point,
     worked first time. So the access point does Wi-Fi onboarding only; the lock
     is paired from Safari, via the handoff above once the board has an address.
     The endpoints are still registered in the captive route table, because the
     same page served by the access point works in a real browser. -->
