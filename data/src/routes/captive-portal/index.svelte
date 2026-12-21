<script lang="ts">
	import { route } from 'sv-router/generated';
	import { saveCaptivePortalConfig, scanWiFi } from '$lib/services/api';
	import type { CaptivePortalConfig, WiFiNetwork, EthConfig, NfcGpioPinsPreset } from '$lib/types/api';
	import HardwareConfig from '$lib/components/HardwareConfig.svelte';
	import PasswordInput from '$lib/components/PasswordInput.svelte';
	import Tabs from '$lib/components/Tabs.svelte';
	import FinishPicker from '$lib/components/FinishPicker.svelte';
	import Icon from '$lib/components/Icon.svelte';
	import UiIcon from '$lib/components/UiIcon.svelte';
	import { diff } from '$lib/utils/objDiff';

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
	let optionalOpen = $state(false);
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
			if (validationError.includes('Setup Code')) optionalOpen = true;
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
		<UiIcon name="check-circle" size={30} class="text-ok" />
		<h1 class="mt-3 text-xl font-bold tracking-tight">Wi-Fi setup complete</h1>
		<p class="mt-3 text-xs text-muted">Board address</p>
		<p class="font-mono text-sm select-all">http://{acquiredIP}/</p>
		<p class="mt-2 text-xs text-muted">{saveMessage}</p>
		<!-- An explicit target also bypasses sv-router when the portal was opened by IP. -->
		<a class="btn btn-primary btn-lg mt-4 w-full" href={continueUrl} target="_blank" rel="noopener">
			Continue in Safari
		</a>
		<p class="mt-2 text-center text-xs text-muted">Camera pairing needs Safari.</p>
	{:else if saved}
		<UiIcon name="alert-circle" size={28} class="text-warn" />
		<h1 class="mt-3 text-xl font-bold tracking-tight">Configuration saved</h1>
		<p class="mt-2 text-sm">{saveMessage}</p>
		<!-- No address: the board keeps its access point up so it remains reachable. -->
		<p class="mt-2 text-sm text-muted">
			No network address yet. Still reachable at
			<a class="link font-mono" href="/eqiva">{boardHost}/eqiva</a>.
		</p>
	{:else}
		<h1 class="text-xl font-bold tracking-tight">Connect device</h1>
		<p class="mt-1 text-xs leading-relaxed text-muted">
			Lock pairing and full settings: open
			<a class="link font-mono" href="/eqiva">{boardHost}/eqiva</a> in Safari.
		</p>
		<!-- Wi-Fi only on purpose: iOS's Captive Network Assistant cannot open a camera
		     sheet, so pressing "Scan Key Card" here closed the window. -->
		<form onsubmit={handleSubmit} class="mt-4 space-y-4" novalidate>
			<Tabs
				tabs={[
					{ id: 'wifi', label: 'Wi-Fi & HomeKit' },
					{ id: 'hardware', label: 'Ethernet & hardware' }
				]}
				bind:active={activeTab}
				label="Setup sections"
				idPrefix="setup"
			/>

			{#if activeTab === 'wifi'}
				<div id="setup-panel-wifi" role="tabpanel" aria-labelledby="setup-tab-wifi" class="space-y-4">
					<div class="field">
						<label class="field-label" for="wifiSsid">Wi-Fi network</label>
						<div class="flex gap-2">
							<input
								type="text"
								id="wifiSsid"
								bind:value={config.wifiSsid}
								placeholder="Network name (SSID)"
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
									<Icon name="refresh" size={18} />
								{/if}
							</button>
						</div>
						{#if showNetworkList && networks.length > 0}
							<div class="mt-1 max-h-48 overflow-y-auto rounded-lg border border-line bg-base-200">
								<div class="border-b border-line px-3 py-2 text-xs font-medium text-muted">
									{networks.length} network{networks.length === 1 ? '' : 's'} nearby
								</div>
								{#each networks as network (network.ssid)}
									<button
										type="button"
										class="flex w-full items-center justify-between gap-2 px-3 py-2.5 text-left hover:bg-base-300"
										onclick={() => selectNetwork(network.ssid)}
									>
										<div class="flex min-w-0 items-center gap-2">
											<span class="truncate text-sm">{network.ssid}</span>
											{#if network.auth === 'OPEN'}<span class="badge">Open</span>{/if}
										</div>
										<div class="flex shrink-0 items-center gap-1.5 text-xs text-muted">
											<UiIcon
												name={network.rssi > -50
													? 'signal-4'
													: network.rssi > -60
														? 'signal-3'
														: network.rssi > -70
															? 'signal-2'
															: 'signal-1'}
												size={16}
											/>
											<span>{network.rssi} dBm</span>
										</div>
									</button>
								{/each}
								<button
									type="button"
									class="w-full border-t border-line px-3 py-2 text-center text-xs text-muted hover:bg-base-300"
									onclick={() => (showNetworkList = false)}
								>
									Close
								</button>
							</div>
						{:else if showNetworkList && networks.length === 0}
							<div class="alert alert-warning mt-1 py-2 text-xs" role="status">
								<span>No networks found. Try scanning again.</span>
							</div>
						{/if}
					</div>

					<div class="field">
						<label class="field-label" for="wifiPassword">Wi-Fi password</label>
						<PasswordInput
							id="wifiPassword"
							bind:value={config.wifiPassword}
							placeholder="Network password"
							maxlength={64}
							disabled={loading}
							autocomplete="off"
						/>
					</div>

					<details class="disclosure" bind:open={optionalOpen}>
						<summary>Setup AP &amp; Apple Home</summary>
						<div class="disclosure-body space-y-4">
							<div class="field">
								<label class="field-label" for="accessPointPassword">New setup AP password</label>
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
								<label class="field-label" for="setupCode">HomeKit setup code</label>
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
								<span class="field-help">8 digits</span>
							</div>

							<div>
								<span class="field-label">HomeKey finish</span>
								<div class="mt-2">
									<FinishPicker bind:value={config.hk_key_color} disabled={loading} />
								</div>
							</div>
						</div>
					</details>
				</div>
			{/if}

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

			{#if error}
				<div class="alert alert-error py-2 text-xs" role="alert">
					<span>{error}</span>
				</div>
			{/if}

			<button type="submit" class="btn btn-primary btn-lg btn-block" disabled={loading || saved}>
				{#if loading}
					<span class="loading-spinner loading-sm"></span>
					Connecting…
				{:else if saved}
					Connected, rebooting…
				{:else}
					Connect &amp; save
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
