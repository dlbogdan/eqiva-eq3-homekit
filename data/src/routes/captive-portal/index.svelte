<script lang="ts">
	import { route } from 'sv-router/generated';
	import { saveCaptivePortalConfig, scanWiFi } from '$lib/services/api';
	import type { CaptivePortalConfig, WiFiNetwork, EthConfig, NfcGpioPinsPreset } from '$lib/types/api';
	import HardwareConfig from '$lib/components/HardwareConfig.svelte';
	import PasswordInput from '$lib/components/PasswordInput.svelte';
	import Tabs from '$lib/components/Tabs.svelte';
	import Icon from '$lib/components/Icon.svelte';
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
	// Whoever served this page. The access point's address while the board is in
	// configuration mode, the board's own LAN address afterwards; hard-coding
	// 192.168.4.1 would be a lie the moment the board has joined a network.
	const boardHost = typeof window === 'undefined' ? '' : window.location.host;
	let error = $state<string | null>(route.meta.captivePortalData?.error ?? null);
	let networks = $state<WiFiNetwork[]>([]);
	let scanning = $state(false);
	let showNetworkList = $state(false);
	let activeTab = $state<'wifi' | 'hardware'>('wifi');
	// svelte-ignore state_referenced_locally
	let saveMessage = $state(saved ? 'Configuration saved successfully.' : '');

	// The link the person taps. Two things about it are measured, not chosen:
	//
	// - It is the **access point's** address, because the board does not forward between
	//   its two interfaces (CONFIG_LWIP_FORWARD is unset), so while the phone is still
	//   associated with the setup access point the home-network address cannot be opened
	//   from it at all - twice confirmed: the blank "waiting to respond" page on
	//   2026-12-02, and a continue link to `http://<board-ip>/` that no phone on the
	//   access point could open, at the door on 2026-12-03.
	// - It is a real link, and the tap on it is the step that leaves iOS's captive window
	//   for Safari. A navigation the page performs itself does not: measured on the phone
	//   the same day, a page reached by a scripted redirect still read
	//   `captive.apple.com` / **Captive Wi-Fi**. So nothing here moves the browser; the
	//   hand-off is `?continue=1`, and the app at that address does the ending and the
	//   waiting, in the page the person wants to be in.
	const apOrigin = $derived(apHost && (apHost.startsWith('http://') ? apHost : `http://${apHost}`));
	// `/eqiva`, not `/`, because that is where the access point serves the app: the
	// captive route table answers `/` with a 302 back to the portal (iOS needs that, it is
	// how the portal window gets its page), and lists only `/captive-portal` and `/eqiva`
	// as shells. Measured on the phone, 2026-12-03, with the link on `/`: the board logged
	// `'/?continue=1' answered as captive (302 to the portal)`, the person landed back on
	// the portal, and the access point stayed up because nothing ever asked it to finish.
	const continueUrl = $derived(apOrigin ? `${apOrigin}/eqiva?continue=1` : '');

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
				return 'Wi-Fi SSID is required (or enable Ethernet)';
			}
			if (config.wifiSsid.length > 32) {
				return 'Wi-Fi SSID must be 32 characters or less';
			}
			if (config.wifiPassword.length > 64) {
				return 'Wi-Fi password must be 64 characters or less';
			}
		} else {
			// If WiFi is provided even with Ethernet, validate it
			if (config.wifiSsid && config.wifiSsid.length > 0) {
				if (config.wifiSsid.length > 32) {
					return 'Wi-Fi SSID must be 32 characters or less';
				}
				if (config.wifiPassword.length > 64) {
					return 'Wi-Fi password must be 64 characters or less';
				}
			}
		}
		if (!validateSetupCode(config.setupCode)) {
			return 'HomeKit Setup Code must be exactly 8 digits';
		}
		return null;
	}

	async function handleScan() {
		scanning = true;
		error = null;
		try {
			const result = await scanWiFi();
			if (result.success) {
				networks = result.data ?? [];
				showNetworkList = true;
			} else {
				error = 'error' in result ? result.error : 'Failed to scan Wi-Fi networks';
			}
		} catch (err) {
			error = err instanceof Error ? err.message : 'Failed to scan Wi-Fi networks';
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

<div class="panel panel-pad">
	{#if saved && continueUrl}
		<h1 class="panel-title text-lg">Wi-Fi setup complete.</h1>
		<p class="mt-2 text-sm text-muted">
			The board is on your network at <span class="font-mono select-all">http://{acquiredIP}/</span>.
			{saveMessage}
		</p>
		<!-- An explicit target also bypasses sv-router when the portal was opened by IP. -->
		<a class="btn btn-primary mt-4 w-full" href={continueUrl} target="_blank" rel="noopener">
			Continue in Safari
		</a>
		<p class="mt-3 text-center text-xs text-muted">
			Open it in <span class="font-semibold">Safari</span>. Registering a lock needs
			the phone camera, which this window cannot open.
		</p>
	{:else if saved}
		<h1 class="panel-title text-lg">Configuration saved.</h1>
		<p class="mt-2 text-sm">{saveMessage}</p>
		<!-- No address, so there is nothing to be handed to: the board keeps its
		     access point up rather than leaving the person with neither. -->
		<p class="mt-2 text-sm">
			Your network did not give the board an address, so it is still reachable at
			<a class="link font-mono" href="/eqiva">{boardHost}/eqiva</a>. Check the
			network name and password, then try again.
		</p>
	{:else}
		<h1 class="text-center text-xl font-bold">Configure Your Device</h1>
		<p class="mb-3 mt-1 text-center text-sm text-muted">
			Enter Wi-Fi credentials and device settings to begin.
		</p>
		<!-- Wi-Fi only, on purpose. Pairing needs the phone's camera, and iOS
		     presents this page inside a Captive Network Assistant window that
		     cannot open a camera sheet - pressing "Scan Key Card" here closed the
		     window and dropped the phone back to the home access point. Safari on
		     the same network can, and the board now serves /eqiva there instead of
		     answering every other path with a 302 to this page. -->
		<p class="mb-5 text-center text-xs leading-relaxed text-muted">
			To pair or forget a lock instead, open this in <span class="font-semibold">Safari</span>:<br />
			<a class="link font-mono" href="/eqiva">{boardHost}/eqiva</a>
		</p>
		<form onsubmit={handleSubmit} class="space-y-4">
			<!-- Tabs -->
			<Tabs
				tabs={[
					{ id: 'wifi', label: 'Wi-Fi & HomeKit' },
					{ id: 'hardware', label: 'Hardware' }
				]}
				bind:active={activeTab}
				label="Setup sections"
				idPrefix="setup"
			/>

			<!-- WiFi Tab -->
			{#if activeTab === 'wifi'}
				<div id="setup-panel-wifi" role="tabpanel" aria-labelledby="setup-tab-wifi" class="space-y-4">
					<div class="field">
						<label class="field-label" for="wifiSsid">Wi-Fi Network Name (SSID)</label>
						<div class="flex gap-2">
							<input
								type="text"
								id="wifiSsid"
								bind:value={config.wifiSsid}
								placeholder="Enter or select your Wi-Fi name"
								class="input flex-1"
								maxlength="32"
								disabled={loading}
								autocomplete="off"
								autocapitalize="none"
								autocorrect="off"
								spellcheck="false"
							/>
							<button
								type="button"
								class="btn btn-square shrink-0"
								onclick={handleScan}
								disabled={scanning || loading}
								title="Scan for networks"
								aria-label="Scan for networks"
							>
								{#if scanning}
									<span class="loading-spinner loading-sm"></span>
								{:else}
									<Icon name="wifi" size={16} />
								{/if}
							</button>
						</div>
						{#if showNetworkList && networks.length > 0}
							<div class="mt-2 max-h-48 overflow-y-auto rounded-lg border border-line bg-base-200">
								<div class="border-b border-line bg-base-300/50 px-3 py-2 text-xs font-medium text-muted">
									Found {networks.length} network{networks.length === 1 ? '' : 's'} — tap to select
								</div>
								{#each networks as network (network.ssid)}
									<button
										type="button"
										class="flex w-full items-center justify-between gap-2 px-3 py-2 text-left hover:bg-base-300"
										onclick={() => selectNetwork(network.ssid)}
									>
										<div class="flex min-w-0 items-center gap-2">
											<Icon name="wifi" size={16} class="shrink-0 text-muted" />
											<span class="truncate">{network.ssid}</span>
											{#if network.auth === 'OPEN'}
												<span class="badge">Open</span>
											{/if}
										</div>
										<div class="flex shrink-0 items-center gap-1 text-xs text-muted">
											{#if network.rssi > -50}
												<span class="text-ok">●●●●</span>
											{:else if network.rssi > -60}
												<span class="text-ok">●●●</span><span class="text-base-300">●</span>
											{:else if network.rssi > -70}
												<span class="text-warn">●●</span><span class="text-base-300">●●</span>
											{:else}
												<span class="text-bad">●</span><span class="text-base-300">●●●</span>
											{/if}
											<span>{network.rssi}dBm</span>
										</div>
									</button>
								{/each}
								<button
									type="button"
									class="w-full border-t border-line px-3 py-2 text-center text-xs text-muted hover:bg-base-300"
									onclick={() => showNetworkList = false}
								>
									Close list
								</button>
							</div>
						{:else if showNetworkList && networks.length === 0}
							<div class="alert alert-warning mt-2 text-xs" role="status">
								<span>No networks found nearby. Try scanning again.</span>
							</div>
						{/if}
					</div>

					<div class="field">
						<label class="field-label" for="wifiPassword">Wi-Fi Password</label>
						<PasswordInput
							id="wifiPassword"
							bind:value={config.wifiPassword}
							placeholder="Enter your Wi-Fi password"
							maxlength={64}
							disabled={loading}
							autocomplete="off"
						/>
					</div>

					<div class="field">
						<label class="field-label" for="accessPointPassword">New Setup AP Password</label>
						<PasswordInput
							id="accessPointPassword"
							bind:value={config.accessPointPassword}
							placeholder="Optional, 8–63 characters"
							maxlength={63}
							disabled={loading}
							autocomplete="new-password"
						/>
						<span class="field-help">Blank keeps the current AP password.</span>
					</div>

					<div class="field">
						<label class="field-label" for="setupCode">HomeKit Setup Code</label>
						<input
							type="text"
							id="setupCode"
							bind:value={config.setupCode}
							placeholder="46637726"
							class="input font-mono tracking-wider"
							maxlength="8"
							inputmode="numeric"
							pattern={'[0-9]{8}'}
							autocomplete="off"
							disabled={loading}
							title="Exactly 8 digits"
						/>
						<span class="field-help">8 digits; Apple Home shows it as 466-37-726.</span>
					</div>

					<div class="field" role="group" aria-labelledby="hkColor">
						<span class="field-label" id="hkColor">HomeKey Finish Color</span>
						<div class="grid grid-cols-2 gap-2">
							{#each colorOptions as color}
								<button
									type="button"
									aria-pressed={config.hk_key_color === color.value}
									class="btn border-transparent {config.hk_key_color === color.value ? 'ring-2 ring-primary ring-offset-2 ring-offset-base-200' : ''} {color.class}"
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
				<div id="setup-panel-hardware" role="tabpanel" aria-labelledby="setup-tab-hardware" class="space-y-4">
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
				<div class="alert alert-error text-xs" role="alert">
					<span>{error}</span>
				</div>
			{/if}

			<!-- Submit Button -->
			<button type="submit" class="btn btn-primary btn-block" disabled={loading || saved}>
				{#if loading}
					<span class="loading-spinner loading-sm"></span>
					Attempting connection...
				{:else if saved}
					Connected! Rebooting...
				{:else}
					Connect &amp; Save
				{/if}
			</button>
		</form>
	{/if}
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
