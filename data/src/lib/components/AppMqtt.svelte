<script lang="ts">
	import { type MqttConfig, CertificateType } from '$lib/types/api';
	import { saveConfig } from '$lib/services/api';
	import { diff } from '$lib/utils/objDiff';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { setPageDirty } from '$lib/stores/dirtyGuard.svelte';
	import { isMetricsReady, systemInfo } from '$lib/stores/system.svelte';
	import CertManager from './CertManager.svelte';
	import PasswordInput from './PasswordInput.svelte';
	import RouteError from './RouteError.svelte';
	import SaveBar from './SaveBar.svelte';
	import Tabs from './Tabs.svelte';

	let {
		mqtt = null,
		error = null
	}: { mqtt?: MqttConfig | null; error?: string | null } = $props();

	const tabs = [
		{ id: 'broker', label: 'Broker' },
		{ id: 'topics', label: 'Topics' },
		{ id: 'ssl', label: 'SSL/TLS' }
	] as const;

	// svelte-ignore state_referenced_locally
	let baseline = $state<MqttConfig>(mqtt ? $state.snapshot(mqtt) : ({} as MqttConfig));
	// svelte-ignore state_referenced_locally
	let config = $state<MqttConfig>(mqtt ? $state.snapshot(mqtt) : ({} as MqttConfig));
	let activeTab = $state<'broker' | 'topics' | 'ssl'>('broker');

	const dirty = $derived(
		Boolean(mqtt) &&
			Object.keys(diff($state.snapshot(baseline), $state.snapshot(config))).length > 0
	);

	$effect(() => {
		setPageDirty(dirty);
		return () => setPageDirty(false);
	});

	const mqttConnected = $derived<boolean | undefined>(
		isMetricsReady() ? systemInfo.mqtt_connected : undefined
	);
	const mqttErrorCode = $derived<number>(systemInfo.mqtt_error_code);
	const mqttErrorMessage = $derived<string | undefined>(systemInfo.mqtt_error_message);

	async function saveMqttConfig(e: Event) {
		e.preventDefault();
		if (!mqtt) return;
		const payload = diff($state.snapshot(baseline), $state.snapshot(config));
		if (Object.keys(payload).length === 0) return;
		try {
			const result = await saveConfig('mqtt', payload);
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

	function plain(node: HTMLInputElement) {
		node.setAttribute('autocomplete', 'off');
		node.setAttribute('autocapitalize', 'none');
		node.setAttribute('autocorrect', 'off');
		node.spellcheck = false;
	}
</script>

<div class="page">
	<div class="page-head items-center">
		<h1 class="page-title">MQTT</h1>
		{#if mqtt}
			<div class="flex flex-wrap items-center gap-2 text-xs" role="status">
				<span
					class="size-2 rounded-full {mqttConnected === true
						? 'bg-ok'
						: mqttConnected === false
							? mqttErrorCode > 0
								? 'bg-bad'
								: 'bg-warn'
							: 'bg-base-300'}"
				></span>
				<span
					class="font-medium {mqttConnected === true
						? 'text-ok'
						: mqttConnected === false
							? mqttErrorCode > 0
								? 'text-bad'
								: 'text-warn'
							: 'text-muted'}"
				>
					{#if mqttConnected === true}
						Connected
					{:else if mqttConnected === false}
						{mqttErrorCode > 0 ? 'Connection error' : 'Disconnected'}
					{:else}
						Checking…
					{/if}
				</span>
				{#if mqttConnected === false && mqttErrorCode > 0}
					<span class="text-bad">{mqttErrorMessage || `Code ${mqttErrorCode}`}</span>
				{/if}
			</div>
		{/if}
	</div>

	{#if !mqtt && error}
		<RouteError {error} />
	{:else if mqtt}
		<form onsubmit={saveMqttConfig} class="space-y-4">
			<Tabs {tabs} bind:active={activeTab} label="MQTT sections" idPrefix="mqtt" />

			{#if activeTab === 'broker'}
				<div
					id="mqtt-panel-broker"
					role="tabpanel"
					aria-labelledby="mqtt-tab-broker"
					class="panel panel-pad space-y-4"
				>
					<div class="grid gap-4 md:grid-cols-3">
						<div class="field md:col-span-2">
							<label class="field-label" for="mqtt-broker">Broker address</label>
							<input
								id="mqtt-broker"
								type="text"
								bind:value={config.mqttBroker}
								placeholder="192.168.1.100"
								class="input"
								{@attach plain}
								required
							/>
						</div>
						<div class="field">
							<label class="field-label" for="mqtt-port">Port</label>
							<input
								id="mqtt-port"
								type="number"
								bind:value={config.mqttPort}
								placeholder="1883"
								class="input"
								required
								min="0"
								max="65535"
							/>
						</div>
					</div>

					<div class="grid gap-4 border-t border-line pt-4 md:grid-cols-2">
						<div class="field">
							<label class="field-label" for="mqtt-user">Username</label>
							<input
								id="mqtt-user"
								type="text"
								bind:value={config.mqttUsername}
								placeholder="homeassistant"
								class="input"
								autocomplete="username"
								autocapitalize="none"
								autocorrect="off"
								spellcheck="false"
							/>
						</div>
						<div class="field">
							<label class="field-label" for="mqtt-pass">Password</label>
							<PasswordInput
								id="mqtt-pass"
								bind:value={config.mqttPassword}
								placeholder="••••••••"
								autocomplete="current-password"
							/>
						</div>
					</div>

					<div class="border-t border-line">
						<label class="switch-row !border-0">
							<div>
								<p class="switch-row-title">Home Assistant discovery</p>
								<p class="switch-row-sub">Publish entities automatically.</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.hassMqttDiscoveryEnabled} />
						</label>
					</div>

					<details class="disclosure">
						<summary>Connection identity</summary>
						<div class="disclosure-body grid gap-4 md:grid-cols-2">
							<div class="field">
								<label class="field-label" for="mqtt-client-id">Client ID</label>
								<input
									id="mqtt-client-id"
									type="text"
									bind:value={config.mqttClientId}
									placeholder="homekey-esp32-lock"
									class="input"
									{@attach plain}
									required
								/>
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-lwt">LWT topic</label>
								<input
									id="mqtt-lwt"
									type="text"
									bind:value={config.lwtTopic}
									placeholder="homekey/lock/status"
									class="input font-mono"
									{@attach plain}
									required
								/>
							</div>
						</div>
					</details>
				</div>
			{/if}

			{#if activeTab === 'topics'}
				<div
					id="mqtt-panel-topics"
					role="tabpanel"
					aria-labelledby="mqtt-tab-topics"
					class="space-y-4"
				>
					<div class="panel panel-pad space-y-4">
						<div class="grid gap-4 border-t-0 md:grid-cols-2">
							<div class="field">
								<label class="field-label" for="mqtt-hk-topic">HomeKey topic</label>
								<input id="mqtt-hk-topic" type="text" bind:value={config.hkTopic} placeholder="homekey/lock/homekey" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-state-topic">Lock state topic</label>
								<input id="mqtt-state-topic" type="text" bind:value={config.lockStateTopic} placeholder="homekey/lock/state" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-state-cmd">Lock state command topic</label>
								<input id="mqtt-state-cmd" type="text" bind:value={config.lockStateCmd} placeholder="homekey/lock/set" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-cstate-cmd">Current state command topic</label>
								<input id="mqtt-cstate-cmd" type="text" bind:value={config.lockCStateCmd} placeholder="homekey/lock/current" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-tstate-cmd">Target state command topic</label>
								<input id="mqtt-tstate-cmd" type="text" bind:value={config.lockTStateCmd} placeholder="homekey/lock/target" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-battery-topic">Battery level topic</label>
								<input id="mqtt-battery-topic" type="text" bind:value={config.btrLvlCmdTopic} placeholder="homekey/lock/battery" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field md:col-span-2">
								<label class="field-label" for="mqtt-alt-topic">Alt action topic</label>
								<input id="mqtt-alt-topic" type="text" bind:value={config.hkAltActionTopic} placeholder="homekey/lock/alt_action" class="input font-mono" {@attach plain} required />
							</div>
						</div>

						<div class="border-t border-line">
							<label class="switch-row">
								<div>
									<p class="switch-row-title">Ignore NFC tags</p>
									<p class="switch-row-sub">Do not publish NFC tag events.</p>
								</div>
								<input type="checkbox" class="switch" bind:checked={config.nfcTagNoPublish} />
							</label>
							<label class="switch-row !border-0">
								<div>
									<p class="switch-row-title">Custom lock states</p>
									<p class="switch-row-sub">Override state payloads and command topics.</p>
								</div>
								<input type="checkbox" class="switch" bind:checked={config.lockEnableCustomState} />
							</label>
						</div>
					</div>

					{#if config.lockEnableCustomState}
						<div class="panel panel-pad space-y-4">
							<div class="grid gap-4 md:grid-cols-2">
								<div class="field">
									<label class="field-label" for="mqtt-custom-pub">State topic (publish)</label>
									<input id="mqtt-custom-pub" type="text" bind:value={config.lockCustomStateTopic} placeholder="homekey/lock/custom_state" class="input font-mono" {@attach plain} />
								</div>
								<div class="field">
									<label class="field-label" for="mqtt-custom-sub">Command topic (subscribe)</label>
									<input id="mqtt-custom-sub" type="text" bind:value={config.lockCustomStateCmd} placeholder="homekey/lock/custom_cmd" class="input font-mono" {@attach plain} />
								</div>
							</div>
							<div class="border-t border-line pt-4">
								<h3 class="text-xs font-semibold text-muted">Custom lock actions</h3>
								<div class="mt-2 grid grid-cols-2 gap-3">
									<div class="field">
										<label class="field-label" for="mqtt-unlock-value">Unlock</label>
										<input id="mqtt-unlock-value" type="number" bind:value={config.customLockActions['UNLOCK']} class="input" />
									</div>
									<div class="field">
										<label class="field-label" for="mqtt-lock-value">Lock</label>
										<input id="mqtt-lock-value" type="number" bind:value={config.customLockActions['LOCK']} class="input" />
									</div>
								</div>
							</div>
							<div class="border-t border-line pt-4">
								<h3 class="text-xs font-semibold text-muted">Custom lock states</h3>
								<div class="mt-2 grid grid-cols-2 gap-3 sm:grid-cols-3">
									<div class="field">
										<label class="field-label" for="mqtt-c-unlocking">Unlocking</label>
										<input id="mqtt-c-unlocking" type="number" bind:value={config.customLockStates['C_UNLOCKING']} class="input" />
									</div>
									<div class="field">
										<label class="field-label" for="mqtt-c-locking">Locking</label>
										<input id="mqtt-c-locking" type="number" bind:value={config.customLockStates['C_LOCKING']} class="input" />
									</div>
									<div class="field">
										<label class="field-label" for="mqtt-c-unlocked">Unlocked</label>
										<input id="mqtt-c-unlocked" type="number" bind:value={config.customLockStates['C_UNLOCKED']} class="input" />
									</div>
									<div class="field">
										<label class="field-label" for="mqtt-c-locked">Locked</label>
										<input id="mqtt-c-locked" type="number" bind:value={config.customLockStates['C_LOCKED']} class="input" />
									</div>
									<div class="field">
										<label class="field-label" for="mqtt-c-jammed">Jammed</label>
										<input id="mqtt-c-jammed" type="number" bind:value={config.customLockStates['C_JAMMED']} class="input" />
									</div>
									<div class="field">
										<label class="field-label" for="mqtt-c-unknown">Unknown</label>
										<input id="mqtt-c-unknown" type="number" bind:value={config.customLockStates['C_UNKNOWN']} class="input" />
									</div>
								</div>
							</div>
						</div>
					{/if}
				</div>
			{/if}

			{#if activeTab === 'ssl'}
				<div
					id="mqtt-panel-ssl"
					role="tabpanel"
					aria-labelledby="mqtt-tab-ssl"
					class="panel panel-pad space-y-4"
				>
					<div class="border-t-0">
						<label class="switch-row !border-0 !pt-0">
							<div>
								<p class="switch-row-title">Enable SSL/TLS</p>
								<p class="switch-row-sub">Encrypt the connection to the broker.</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.useSSL} />
						</label>
					</div>

					{#if config.useSSL}
						<label class="alert alert-warning flex cursor-pointer items-center justify-between gap-3" role="alert">
							<div>
								<p class="text-sm font-semibold">Disable hostname verification</p>
								<p class="text-xs text-muted">Testing only; accepts any broker certificate hostname.</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.allowInsecure} />
						</label>

						<p class="field-help">Certificate uploads apply immediately.</p>
						<div class="pt-1">
							<CertManager
								certType={CertificateType.MQTT_CLIENT}
								keyType={CertificateType.MQTT_PRIVATE_KEY}
								caType={CertificateType.MQTT_CA}
								mode="mqtt"
							/>
						</div>
					{/if}
				</div>
			{/if}

			<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply MQTT settings." />
		</form>
	{/if}
</div>
