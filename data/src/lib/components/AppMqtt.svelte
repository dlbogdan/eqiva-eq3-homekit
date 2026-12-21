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
	<div class="page-head">
		<div>
			<h1 class="page-title">MQTT</h1>
			<p class="page-sub">Broker, topics, and TLS for Home Assistant.</p>
		</div>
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
					<div>
						<h2 class="panel-title">Broker Configuration</h2>
						<p class="panel-sub">Broker settings and Home Assistant discovery.</p>
					</div>

					<div class="flex flex-wrap items-center gap-3 rounded-lg border border-line bg-base-300/50 px-3 py-2.5" role="status">
						<div class="flex items-center gap-2">
							<span
								class="inline-flex h-2.5 w-2.5 rounded-full {mqttConnected === true
									? 'bg-ok'
									: mqttConnected === false
										? mqttErrorCode > 0
											? 'bg-bad'
											: 'bg-warn'
										: 'bg-base-300'}"
							></span>
							<span class="text-sm font-medium">
								{#if mqttConnected === true}
									<span class="text-ok">Connected</span>
								{:else if mqttConnected === false}
									{#if mqttErrorCode > 0}
										<span class="text-bad">Error</span>
									{:else}
										<span class="text-warn">Disconnected</span>
									{/if}
								{:else}
									<span class="text-muted">Checking connection…</span>
								{/if}
							</span>
						</div>
						{#if mqttConnected === false && mqttErrorCode > 0 && mqttErrorMessage}
							<span class="text-xs text-bad">({mqttErrorMessage})</span>
						{/if}
						{#if mqttConnected === false && mqttErrorCode > 0 && !mqttErrorMessage}
							<span class="text-xs text-bad">(Code: {mqttErrorCode})</span>
						{/if}
					</div>

					<div class="grid gap-4 md:grid-cols-2">
						<div class="field">
							<label class="field-label" for="mqtt-broker">Broker Address</label>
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
						<div class="field md:col-span-2">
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
						<div class="field md:col-span-2">
							<label class="field-label" for="mqtt-lwt">LWT Topic</label>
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

					<label class="switch-row">
						<div>
							<p class="switch-row-title">Home Assistant MQTT Discovery</p>
							<p class="switch-row-sub">Automatic discovery in Home Assistant</p>
						</div>
						<input type="checkbox" class="switch" bind:checked={config.hassMqttDiscoveryEnabled} />
					</label>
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
						<div>
							<h2 class="panel-title">Topic Configuration</h2>
							<p class="panel-sub">Topics published and subscribed.</p>
						</div>

						<div class="grid gap-4 md:grid-cols-2">
							<div class="field">
								<label class="field-label" for="mqtt-hk-topic">HomeKey Topic</label>
								<input id="mqtt-hk-topic" type="text" bind:value={config.hkTopic} placeholder="homekey/lock/homekey" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-state-topic">Lock State Topic</label>
								<input id="mqtt-state-topic" type="text" bind:value={config.lockStateTopic} placeholder="homekey/lock/state" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-state-cmd">Lock State Command</label>
								<input id="mqtt-state-cmd" type="text" bind:value={config.lockStateCmd} placeholder="homekey/lock/set" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-cstate-cmd">Lock Current State Command</label>
								<input id="mqtt-cstate-cmd" type="text" bind:value={config.lockCStateCmd} placeholder="homekey/lock/current" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-tstate-cmd">Lock Target State Command</label>
								<input id="mqtt-tstate-cmd" type="text" bind:value={config.lockTStateCmd} placeholder="homekey/lock/target" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-battery-topic">Battery Level Topic</label>
								<input id="mqtt-battery-topic" type="text" bind:value={config.btrLvlCmdTopic} placeholder="homekey/lock/battery" class="input font-mono" {@attach plain} required />
							</div>
							<div class="field md:col-span-2">
								<label class="field-label" for="mqtt-alt-topic">Alt Action Topic</label>
								<input id="mqtt-alt-topic" type="text" bind:value={config.hkAltActionTopic} placeholder="homekey/lock/alt_action" class="input font-mono" {@attach plain} required />
							</div>
						</div>

						<label class="switch-row">
							<div>
								<p class="switch-row-title">Ignore NFC Tags</p>
								<p class="switch-row-sub">Do not publish NFC tag events</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.nfcTagNoPublish} />
						</label>

						<label class="switch-row">
							<div>
								<p class="switch-row-title">Custom Lock States</p>
								<p class="switch-row-sub">Enable custom lock state mappings</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.lockEnableCustomState} />
						</label>
					</div>

					{#if config.lockEnableCustomState}
						<div class="grid gap-4 lg:grid-cols-2">
							<div class="panel panel-pad space-y-3">
								<div class="field">
									<label class="field-label" for="mqtt-custom-pub">Payload Topic (Pub)</label>
									<input id="mqtt-custom-pub" type="text" bind:value={config.lockCustomStateTopic} placeholder="homekey/lock/custom_state" class="input font-mono" {@attach plain} />
								</div>
								<fieldset class="subpanel">
									<legend class="px-1 text-xs font-semibold text-muted">Custom Lock Actions</legend>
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
								</fieldset>
							</div>

							<div class="panel panel-pad space-y-3">
								<div class="field">
									<label class="field-label" for="mqtt-custom-sub">Command Topic (Sub)</label>
									<input id="mqtt-custom-sub" type="text" bind:value={config.lockCustomStateCmd} placeholder="homekey/lock/custom_cmd" class="input font-mono" {@attach plain} />
								</div>
								<fieldset class="subpanel">
									<legend class="px-1 text-xs font-semibold text-muted">Custom Lock States</legend>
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
								</fieldset>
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
					<div>
						<h2 class="panel-title">SSL/TLS Configuration</h2>
						<p class="panel-sub">Encrypt the MQTT connection with TLS certificates.</p>
					</div>

					<label class="switch-row">
						<div>
							<p class="switch-row-title">Enable SSL/TLS</p>
							<p class="switch-row-sub">Use an encrypted connection to the broker</p>
						</div>
						<input type="checkbox" class="switch" bind:checked={config.useSSL} />
					</label>

					{#if config.useSSL}
						<label class="alert alert-warning flex cursor-pointer items-center justify-between gap-3">
							<div>
								<p class="font-semibold text-sm">Disable hostname verification</p>
								<p class="text-xs text-muted">
									Accepts any broker certificate name. Testing only; disables MITM protection.
								</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.allowInsecure} />
						</label>

						<p class="field-help">
							Certificate uploads apply immediately.
						</p>
						<CertManager
							certType={CertificateType.MQTT_CLIENT}
							keyType={CertificateType.MQTT_PRIVATE_KEY}
							caType={CertificateType.MQTT_CA}
							mode="mqtt"
						/>
					{/if}
				</div>
			{/if}

			<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply MQTT settings." />
		</form>
	{/if}
</div>
