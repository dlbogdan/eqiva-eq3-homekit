<script lang="ts">
	import { factoryReset, rebootDevice, resetWifi, saveConfig, startConfigAP } from '$lib/services/api';
	import { CertificateType, type MiscConfig } from '$lib/types/api';
	import { deviceIdentifier, MAX_DEVICE_NAME_LENGTH, trimDeviceName } from '$lib/utils/deviceName';
	import { diff } from '$lib/utils/objDiff';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { confirm } from '$lib/stores/confirm.svelte';
	import { setPageDirty } from '$lib/stores/dirtyGuard.svelte';
	import CertManager from '$lib/components/CertManager.svelte';
	import PasswordInput from './PasswordInput.svelte';
	import RouteError from './RouteError.svelte';
	import SaveBar from './SaveBar.svelte';
	import Tabs from './Tabs.svelte';

	let {
		misc = null,
		error = null
	}: { misc?: MiscConfig | null; error?: string | null } = $props();

	const tabs = [
		{ id: 'network', label: 'Network' },
		{ id: 'security', label: 'Security' },
		{ id: 'maintenance', label: 'Maintenance' }
	] as const;

	let activeTab = $state<'network' | 'security' | 'maintenance'>('network');
	let busyAction = $state('');

	// svelte-ignore state_referenced_locally
	let baseline = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));
	// svelte-ignore state_referenced_locally
	let config = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));

	const dirty = $derived(
		Boolean(misc) &&
			Object.keys(diff($state.snapshot(baseline), $state.snapshot(config))).length > 0
	);
	const derivedIdentifier = $derived(deviceIdentifier(config.deviceName ?? ''));
	const friendlyDisplayName = $derived(trimDeviceName(config.deviceName ?? ''));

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

	async function startAP() {
		if (busyAction) return;
		const ok = await confirm({
			title: 'Start setup access point?',
			message: 'This raises the setup access point and drops the current Wi-Fi connection.',
			confirmLabel: 'Start AP'
		});
		if (!ok) return;
		busyAction = 'ap';
		try {
			await startConfigAP();
		} finally {
			busyAction = '';
		}
	}

	async function forgetWifi() {
		if (busyAction) return;
		const ok = await confirm({
			title: 'Reset Wi-Fi?',
			message: 'Erases stored Wi-Fi credentials and starts the setup AP.',
			confirmLabel: 'Reset Wi-Fi',
			danger: true
		});
		if (!ok) return;
		busyAction = 'wifi';
		try {
			await resetWifi();
		} finally {
			busyAction = '';
		}
	}

	async function eraseToFactoryDefaults() {
		if (busyAction) return;
		const ok = await confirm({
			title: 'Reset to factory defaults?',
			message: dirty
				? 'This erases all saved settings, Wi-Fi credentials, Apple Home pairings, certificates, lock registration and access codes, including your unsaved changes, then restarts into setup mode. This cannot be undone.'
				: 'This erases all saved settings, Wi-Fi credentials, Apple Home pairings, certificates, lock registration and access codes, then restarts into setup mode. This cannot be undone.',
			confirmLabel: 'Erase and restart',
			danger: true
		});
		if (!ok) return;
		busyAction = 'factory';
		try {
			await factoryReset();
		} finally {
			busyAction = '';
		}
	}

	async function reboot() {
		if (busyAction) return;
		const ok = await confirm({
			title: 'Reboot device?',
			message: dirty
				? 'This restarts the board and discards your unsaved changes.'
				: 'This restarts the board. The web interface reconnects automatically.',
			confirmLabel: 'Reboot',
			danger: dirty
		});
		if (!ok) return;
		busyAction = 'reboot';
		try {
			await rebootDevice();
		} finally {
			busyAction = '';
		}
	}
</script>

<div class="page">
	<div class="page-head">
		<div>
			<h1 class="page-title">Settings</h1>
			<p class="page-sub">Network recovery, web security, and device maintenance.</p>
		</div>
	</div>

	{#if !misc && error}
		<RouteError {error} />
	{:else if misc}
		<form onsubmit={saveConfigForm} class="space-y-4">
			<Tabs {tabs} bind:active={activeTab} label="Settings sections" idPrefix="settings" />

			{#if activeTab === 'network'}
				<div
					id="settings-panel-network"
					role="tabpanel"
					aria-labelledby="settings-tab-network"
					class="space-y-4"
				>
					<div class="panel panel-pad space-y-4">
						<div>
							<h2 class="panel-title">Device Name</h2>
							<p class="panel-sub">
								One name for Apple Home, the web interface, Home Assistant, and hostname.
							</p>
						</div>

						<div class="field max-w-md">
							<label class="field-label" for="device-name">Device Name</label>
							<input
								id="device-name"
								type="text"
								bind:value={config.deviceName}
								placeholder="Front Door"
								maxlength={MAX_DEVICE_NAME_LENGTH}
								class="input"
								autocapitalize="words"
								required
							/>
							<span class="field-help">
								Spaces are allowed. The hostname replaces spaces and other unsupported
								characters with hyphens automatically; MQTT client ID and topics stay stable.
							</span>
						</div>

						{#if derivedIdentifier}
							<div class="grid gap-2 sm:grid-cols-2">
								<div class="subpanel">
									<div class="text-[11.5px] text-muted">Hostname</div>
									<div class="mt-1 font-mono text-sm break-all">{derivedIdentifier}.local</div>
								</div>
								<div class="subpanel">
									<div class="text-[11.5px] text-muted">Apple Home / Home Assistant</div>
									<div class="mt-1 text-sm break-all">{friendlyDisplayName || '—'}</div>
								</div>
							</div>
						{:else}
							<p class="field-help">
								No letters or digits remain for a hostname; the device's MAC-based default name is
								used instead.
							</p>
						{/if}

						<p class="field-help">
							MQTT client ID and topics do not change when the device name changes.
						</p>
					</div>

					<div class="panel panel-pad space-y-4">
						<div>
							<h2 class="panel-title">Wi-Fi Loss Recovery</h2>
							<p class="panel-sub">
								Raise the setup AP when the network is gone, then reboot onto stored credentials
								once the portal is idle. Ignored on Ethernet.
							</p>
						</div>

						<label class="switch-row">
							<div>
								<p class="switch-row-title">Enable Wi-Fi loss recovery</p>
								<p class="switch-row-sub">Raise the AP when the uplink stays down.</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.apOnWifiLossEnabled} />
						</label>

						<div class="grid gap-4 sm:grid-cols-2">
							<div class="field">
								<label class="field-label" for="ap-grace">Grace Period (s)</label>
								<input
									id="ap-grace"
									type="number"
									min="0"
									max="3600"
									bind:value={config.apOnWifiLossGraceSeconds}
									class="input"
								/>
							</div>
							<div class="field">
								<label class="field-label" for="ap-idle">Portal Idle Timeout (s)</label>
								<input
									id="ap-idle"
									type="number"
									min="0"
									max="3600"
									bind:value={config.apPortalTimeoutSeconds}
									class="input"
								/>
							</div>
						</div>
						<p class="field-help">
							Grace period is continuous downtime. Set either value to 0 to disable it: 0 grace
							means no portal; 0 timeout keeps the portal open until reset.
						</p>
					</div>

					<div class="panel panel-pad flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
						<div>
							<h2 class="panel-title">Wi-Fi actions</h2>
							<p class="panel-sub">Start the setup access point or erase stored Wi-Fi credentials.</p>
						</div>
						<div class="flex flex-wrap gap-2">
							<button
								type="button"
								class="btn btn-sm"
								disabled={busyAction !== ''}
								onclick={startAP}
							>
								{#if busyAction === 'ap'}
									<span class="loading-spinner loading-xs"></span>
								{/if}
								Start AP
							</button>
							<button
								type="button"
								class="btn btn-sm btn-danger"
								disabled={busyAction !== ''}
								onclick={forgetWifi}
							>
								{#if busyAction === 'wifi'}
									<span class="loading-spinner loading-xs"></span>
								{/if}
								Reset Wi-Fi
							</button>
						</div>
					</div>
				</div>
			{/if}

			{#if activeTab === 'security'}
				<div
					id="settings-panel-security"
					role="tabpanel"
					aria-labelledby="settings-tab-security"
					class="space-y-4"
				>
					<div class="panel panel-pad space-y-4">
						<div>
							<h2 class="panel-title">Web Authentication</h2>
							<p class="panel-sub">Require login to open the web interface.</p>
						</div>

						<label class="switch-row">
							<div>
								<p class="switch-row-title">Enable Web Authentication</p>
								<p class="switch-row-sub">Require login to access the web interface</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.webAuthEnabled} />
						</label>

						{#if config.webAuthEnabled}
							<div class="grid gap-4 sm:grid-cols-2">
								<div class="field">
									<label class="field-label" for="web-user">Username</label>
									<input
										id="web-user"
										type="text"
										bind:value={config.webUsername}
										placeholder="admin"
										class="input"
										autocomplete="username"
										autocapitalize="none"
										autocorrect="off"
										spellcheck="false"
									/>
								</div>
								<div class="field">
									<label class="field-label" for="web-pass">Password</label>
									<PasswordInput
										id="web-pass"
										bind:value={config.webPassword}
										placeholder="••••••••"
										autocomplete="new-password"
									/>
								</div>
							</div>
						{/if}
					</div>

					<div class="panel panel-pad space-y-4">
						<div>
							<h2 class="panel-title">HTTPS Encryption</h2>
							<p class="panel-sub">Protect the web interface with HTTPS.</p>
						</div>

						<label class="switch-row">
							<div>
								<p class="switch-row-title">Enable HTTPS</p>
								<p class="switch-row-sub">Serve the web interface over HTTPS (port 443)</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.webHttpsEnabled} />
						</label>

						{#if config.webHttpsEnabled}
							<div class="alert alert-warning" role="alert">
								<span class="mt-0.5 shrink-0 font-semibold">!</span>
								<div>
									<p class="font-semibold">Device Reboot Required</p>
									<p class="text-xs text-muted">HTTPS settings require a device reboot to take effect.</p>
								</div>
							</div>
							<p class="field-help">
								Certificate uploads apply immediately.
							</p>
							<CertManager
								certType={CertificateType.HTTPS_SERVER_CERT}
								keyType={CertificateType.HTTPS_PRIVATE_KEY}
								caType={CertificateType.HTTPS_CA_CERT}
								mode="https"
							/>
						{/if}
					</div>

					<div class="panel panel-pad space-y-3">
						<div>
							<h2 class="panel-title">HomeSpan OTA Password</h2>
							<p class="panel-sub">
								For HomeSpan's device configuration mode. See the
								<a
									class="link"
									href="https://github.com/HomeSpan/HomeSpan/blob/master/docs/UserGuide.md#device-configuration-mode"
									target="_blank"
									rel="noopener"
								>
									HomeSpan User Guide
								</a>.
							</p>
						</div>
						<div class="field max-w-sm">
							<label class="field-label" for="ota-passwd">OTA Password</label>
							<PasswordInput
								id="ota-passwd"
								bind:value={config.otaPasswd}
								autocomplete="new-password"
							/>
						</div>
					</div>
				</div>
			{/if}

			{#if activeTab === 'maintenance'}
				<div
					id="settings-panel-maintenance"
					role="tabpanel"
					aria-labelledby="settings-tab-maintenance"
					class="space-y-4"
				>
					<div class="panel panel-pad flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
						<div>
							<h2 class="panel-title">Reboot device</h2>
							<p class="panel-sub">Restart the board. This page reconnects automatically.</p>
						</div>
						<button
							type="button"
							class="btn btn-sm shrink-0"
							disabled={busyAction !== ''}
							onclick={reboot}
						>
							{#if busyAction === 'reboot'}
								<span class="loading-spinner loading-xs"></span>
							{/if}
							Reboot
						</button>
					</div>

					<div class="panel danger-panel panel-pad flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
						<div>
							<h2 class="panel-title">Factory defaults</h2>
							<p class="panel-sub">
								Erase all saved settings, Wi-Fi credentials, Apple Home pairings, certificates,
								lock registration and access codes, then restart into setup mode. Firmware and
								the web interface stay installed.
							</p>
						</div>
						<button
							type="button"
							class="btn btn-danger btn-sm shrink-0"
							disabled={busyAction !== ''}
							onclick={eraseToFactoryDefaults}
						>
							{#if busyAction === 'factory'}
								<span class="loading-spinner loading-xs"></span>
							{/if}
							Factory defaults
						</button>
					</div>
				</div>
			{/if}

			{#if activeTab !== 'maintenance' || dirty}
				<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply system settings." />
			{/if}
		</form>
	{/if}
</div>
