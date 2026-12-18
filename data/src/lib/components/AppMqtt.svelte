<script lang="ts">
	import { type MqttConfig, CertificateType } from '$lib/types/api';
	import { saveConfig } from '$lib/services/api';
	import { diff } from '$lib/utils/objDiff';
	import CertManager from './CertManager.svelte';
	import SaveBar from './SaveBar.svelte';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { systemInfo } from '$lib/stores/system.svelte';

	let {
		mqtt = null,
		error = null
	}: { mqtt?: MqttConfig | null; error?: string | null } = $props();

	// svelte-ignore state_referenced_locally
	let baseline = $state<MqttConfig>(mqtt ? $state.snapshot(mqtt) : ({} as MqttConfig));
	// svelte-ignore state_referenced_locally
	let config = $state<MqttConfig>(mqtt ? $state.snapshot(mqtt) : ({} as MqttConfig));
	let activeTab = $state<'broker' | 'topics' | 'ssl'>('broker');

	const dirty = $derived(
		Boolean(mqtt) &&
			Object.keys(diff($state.snapshot(baseline), $state.snapshot(config))).length > 0
	);

	const mqttConnected = $derived<boolean>(systemInfo.mqtt_connected);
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
</script>

<div class="page">
	<div class="page-head">
		<div>
			<h1 class="page-title">MQTT</h1>
			<p class="page-sub">Broker connection, topic mappings, and TLS certificates for Home Assistant.</p>
		</div>
	</div>

	{#if !mqtt && error}
		<div class="alert alert-error"><span>Error: {error}</span></div>
	{:else if mqtt}
		<form onsubmit={saveMqttConfig} class="space-y-4">
			<div class="tabs" role="tablist" aria-label="MQTT sections">
				<button
					type="button"
					role="tab"
					aria-selected={activeTab === 'broker'}
					class="tab {activeTab === 'broker' ? 'tab-active' : ''}"
					onclick={() => (activeTab = 'broker')}
				>
					Broker
				</button>
				<button
					type="button"
					role="tab"
					aria-selected={activeTab === 'topics'}
					class="tab {activeTab === 'topics' ? 'tab-active' : ''}"
					onclick={() => (activeTab = 'topics')}
				>
					Topics
				</button>
				<button
					type="button"
					role="tab"
					aria-selected={activeTab === 'ssl'}
					class="tab {activeTab === 'ssl' ? 'tab-active' : ''}"
					onclick={() => (activeTab = 'ssl')}
				>
					SSL/TLS
				</button>
			</div>

			{#if activeTab === 'broker'}
				<div class="panel panel-pad space-y-4">
					<div>
						<h2 class="panel-title">Broker Configuration</h2>
						<p class="panel-sub">Configure the MQTT broker connection settings.</p>
					</div>

					<div class="flex flex-wrap items-center gap-3 rounded-lg border border-line bg-base-300/50 px-3 py-2.5">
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
									<span class="text-muted">Unknown</span>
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
							/>
						</div>
						<div class="field">
							<label class="field-label" for="mqtt-pass">Password</label>
							<input
								id="mqtt-pass"
								type="password"
								bind:value={config.mqttPassword}
								placeholder="••••••••"
								class="input"
							/>
						</div>
						<div class="field md:col-span-2">
							<label class="field-label" for="mqtt-lwt">LWT Topic</label>
							<input
								id="mqtt-lwt"
								type="text"
								bind:value={config.lwtTopic}
								placeholder="homekey/lock/status"
								class="input"
								required
							/>
						</div>
					</div>

					<label class="switch-row">
						<div>
							<p class="switch-row-title">Home Assistant MQTT Discovery</p>
							<p class="switch-row-sub">Enable automatic device discovery in Home Assistant</p>
						</div>
						<input type="checkbox" class="switch" bind:checked={config.hassMqttDiscoveryEnabled} />
					</label>
				</div>
			{/if}

			{#if activeTab === 'topics'}
				<div class="space-y-4">
					<div class="panel panel-pad space-y-4">
						<div>
							<h2 class="panel-title">Topic Configuration</h2>
							<p class="panel-sub">Configure MQTT topics for different events.</p>
						</div>

						<div class="grid gap-4 md:grid-cols-2">
							<div class="field">
								<label class="field-label" for="mqtt-hk-topic">HomeKey Topic</label>
								<input id="mqtt-hk-topic" type="text" bind:value={config.hkTopic} placeholder="homekey/lock/homekey" class="input font-mono" required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-state-topic">Lock State Topic</label>
								<input id="mqtt-state-topic" type="text" bind:value={config.lockStateTopic} placeholder="homekey/lock/state" class="input font-mono" required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-state-cmd">Lock State Command</label>
								<input id="mqtt-state-cmd" type="text" bind:value={config.lockStateCmd} placeholder="homekey/lock/set" class="input font-mono" required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-cstate-cmd">Lock Current State Command</label>
								<input id="mqtt-cstate-cmd" type="text" bind:value={config.lockCStateCmd} placeholder="homekey/lock/current" class="input font-mono" required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-tstate-cmd">Lock Target State Command</label>
								<input id="mqtt-tstate-cmd" type="text" bind:value={config.lockTStateCmd} placeholder="homekey/lock/target" class="input font-mono" required />
							</div>
							<div class="field">
								<label class="field-label" for="mqtt-battery-topic">Battery Level Topic</label>
								<input id="mqtt-battery-topic" type="text" bind:value={config.btrLvlCmdTopic} placeholder="homekey/lock/battery" class="input font-mono" required />
							</div>
							<div class="field md:col-span-2">
								<label class="field-label" for="mqtt-alt-topic">Alt Action Topic</label>
								<input id="mqtt-alt-topic" type="text" bind:value={config.hkAltActionTopic} placeholder="homekey/lock/alt_action" class="input font-mono" required />
							</div>
						</div>

						<label class="switch-row">
							<div>
								<p class="switch-row-title">Ignore NFC Tags</p>
								<p class="switch-row-sub">Do not publish NFC tag events to MQTT</p>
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
									<input id="mqtt-custom-pub" type="text" bind:value={config.lockCustomStateTopic} placeholder="homekey/lock/custom_state" class="input font-mono" />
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
									<input id="mqtt-custom-sub" type="text" bind:value={config.lockCustomStateCmd} placeholder="homekey/lock/custom_cmd" class="input font-mono" />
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
				<div class="panel panel-pad space-y-4">
					<div>
						<h2 class="panel-title">SSL/TLS Configuration</h2>
						<p class="panel-sub">Secure your MQTT connection with TLS certificates.</p>
					</div>

					<label class="switch-row">
						<div>
							<p class="switch-row-title">Enable SSL/TLS</p>
							<p class="switch-row-sub">Use encrypted connection to the broker</p>
						</div>
						<input type="checkbox" class="switch" bind:checked={config.useSSL} />
					</label>

					{#if config.useSSL}
						<label class="alert alert-error flex cursor-pointer items-center justify-between gap-3">
							<div>
								<p class="font-semibold text-sm">Skip CN validation</p>
								<p class="text-xs text-bad">Leave it disabled if you don't know</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.allowInsecure} />
						</label>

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
