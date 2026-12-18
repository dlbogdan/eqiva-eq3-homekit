<script lang="ts">
	import { rebootDevice, resetWifi, saveConfig, startConfigAP } from '$lib/services/api';
	import { CertificateType, type MiscConfig } from '$lib/types/api';
	import { diff } from '$lib/utils/objDiff';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import CertManager from '$lib/components/CertManager.svelte';
	import SaveBar from './SaveBar.svelte';

	let {
		misc = null,
		error = null
	}: { misc?: MiscConfig | null; error?: string | null } = $props();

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

	async function runAction(name: string, action: () => Promise<void>) {
		if (busyAction) return;
		busyAction = name;
		try {
			await action();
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
		<div class="alert alert-error"><span>Error: {error}</span></div>
	{:else if misc}
		<form onsubmit={saveConfigForm} class="space-y-4">
			<div class="tabs" role="tablist" aria-label="Settings sections">
				<button
					type="button"
					role="tab"
					aria-selected={activeTab === 'network'}
					class="tab {activeTab === 'network' ? 'tab-active' : ''}"
					onclick={() => (activeTab = 'network')}
				>
					Network
				</button>
				<button
					type="button"
					role="tab"
					aria-selected={activeTab === 'security'}
					class="tab {activeTab === 'security' ? 'tab-active' : ''}"
					onclick={() => (activeTab = 'security')}
				>
					Security
				</button>
				<button
					type="button"
					role="tab"
					aria-selected={activeTab === 'maintenance'}
					class="tab {activeTab === 'maintenance' ? 'tab-active' : ''}"
					onclick={() => (activeTab = 'maintenance')}
				>
					Maintenance
				</button>
			</div>

			{#if activeTab === 'network'}
				<div class="space-y-4">
					<div class="panel panel-pad space-y-4">
						<div>
							<h2 class="panel-title">Wi-Fi Loss Recovery</h2>
							<p class="panel-sub">
								Raise the device's own access point when its network stays away, then reboot back onto
								the stored credentials once that portal has been idle. Does nothing on an Ethernet device.
							</p>
						</div>

						<label class="switch-row">
							<div>
								<p class="switch-row-title">Enable Wi-Fi loss recovery</p>
								<p class="switch-row-sub">Raise the access point when the uplink stays down.</p>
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
							The grace period is continuous downtime, so a router that comes back inside it never puts
							the lock into portal mode. Either value of 0 switches its half off: no portal, or a portal
							that stays open until the device is reset.
						</p>
					</div>

					<div class="panel panel-pad flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
						<div>
							<h2 class="panel-title">Wi-Fi actions</h2>
							<p class="panel-sub">Start the configuration access point or erase the stored Wi-Fi credentials.</p>
						</div>
						<div class="flex flex-wrap gap-2">
							<button
								type="button"
								class="btn btn-sm"
								disabled={busyAction !== ''}
								onclick={() =>
									runAction('ap', async () => {
										if (
											confirm(
												'This will start the configuration AP, please confirm.\n\nNote that the WiFi connection will be dropped.'
											)
										) {
											await startConfigAP();
										}
									})}
							>
								Start AP
							</button>
							<button
								type="button"
								class="btn btn-sm btn-danger"
								disabled={busyAction !== ''}
								onclick={() =>
									runAction('wifi', async () => {
										if (confirm('This will reset the WiFi credentials, please confirm.')) {
											await resetWifi();
										}
									})}
							>
								Reset WiFi
							</button>
						</div>
					</div>
				</div>
			{/if}

			{#if activeTab === 'security'}
				<div class="space-y-4">
					<div class="panel panel-pad space-y-4">
						<div>
							<h2 class="panel-title">Web Authentication</h2>
							<p class="panel-sub">Configure web interface authentication settings.</p>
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
									/>
								</div>
								<div class="field">
									<label class="field-label" for="web-pass">Password</label>
									<input
										id="web-pass"
										type="password"
										bind:value={config.webPassword}
										placeholder="••••••••"
										class="input"
									/>
								</div>
							</div>
						{/if}
					</div>

					<div class="panel panel-pad space-y-4">
						<div>
							<h2 class="panel-title">HTTPS Encryption</h2>
							<p class="panel-sub">Secure the web interface with SSL/TLS encryption.</p>
						</div>

						<label class="switch-row">
							<div>
								<p class="switch-row-title">Enable HTTPS</p>
								<p class="switch-row-sub">Access the web interface securely via HTTPS (Port 443)</p>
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
								<a
									class="link"
									href="https://github.com/HomeSpan/HomeSpan/blob/master/docs/UserGuide.md#device-configuration-mode"
								>
									HomeSpan User Guide
								</a>
							</p>
						</div>
						<div class="field max-w-sm">
							<label class="field-label" for="ota-passwd">OTA Password</label>
							<input id="ota-passwd" type="password" bind:value={config.otaPasswd} class="input" />
						</div>
					</div>
				</div>
			{/if}

			{#if activeTab === 'maintenance'}
				<div class="panel panel-pad flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
					<div>
						<h2 class="panel-title">Reboot device</h2>
						<p class="panel-sub">Restart the board. The web interface reconnects automatically.</p>
					</div>
					<button
						type="button"
						class="btn btn-sm shrink-0"
						disabled={busyAction !== ''}
						onclick={() =>
							runAction('reboot', async () => {
								if (confirm('This will restart the device, please confirm.')) {
									await rebootDevice();
								}
							})}
					>
						{#if busyAction === 'reboot'}
							<span class="loading-spinner loading-xs"></span>
						{/if}
						Reboot
					</button>
				</div>
			{/if}

			{#if activeTab !== 'maintenance'}
				<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply system settings." />
			{/if}
		</form>
	{/if}
</div>
