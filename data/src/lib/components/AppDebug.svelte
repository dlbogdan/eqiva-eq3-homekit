<script lang="ts">
	import { searchParams } from 'sv-router';
	import { isMetricsReady, isSysinfoReady, systemInfo } from '$lib/stores/system.svelte';
	import { calculateWifiSignal } from '$lib/utils/wifi.js';
	import EqivaBoltTest from '$lib/components/EqivaBoltTest.svelte';
	import EqivaLinkSettings from '$lib/components/EqivaLinkSettings.svelte';
	import LogViewer from '$lib/components/LogViewer.svelte';
	import Tabs from './Tabs.svelte';

	const version: string = __DEV__ ? 'dev' : __VERSION__;

	const tabs = [
		{ id: 'details', label: 'Device Details' },
		{ id: 'lock', label: 'Lock' },
		{ id: 'logs', label: 'Logs' }
	] as const;

	type TabId = (typeof tabs)[number]['id'];

	function initialTab(): TabId {
		const requested = searchParams.get('tab');
		return tabs.some((tab) => tab.id === requested) ? (requested as TabId) : 'details';
	}

	let activeTab = $state<TabId>(initialTab());

	const metricsReady = $derived(isMetricsReady());
	const infoReady = $derived(isSysinfoReady());
	const wifiSignal = $derived(calculateWifiSignal(systemInfo?.wifi_rssi));
	const nfcValue = $derived(
		!metricsReady
			? 'Checking…'
			: systemInfo.nfc_reader_type === 3
				? 'Not configured'
				: systemInfo.nfc_connected
					? 'Ready'
					: 'Disconnected'
	);

	function formatUptime(ms: number): string {
		const s = Math.floor(ms / 1000);
		const d = Math.floor(s / 86400), h = Math.floor((s % 86400) / 3600), m = Math.floor((s % 3600) / 60);
		if (d) return `${d} d ${h} h`;
		if (h) return `${h} h ${m} m`;
		if (m) return `${m} m`;
		return `${s} s`;
	}

	function formatBytes(bytes: number): string {
		return bytes >= 1048576 ? `${(bytes / 1048576).toFixed(2)} MB` : `${(bytes / 1024).toFixed(1)} KB`;
	}
</script>

<div class="page">
	<div class="page-head">
		<h1 class="page-title">Debug</h1>
	</div>

	<Tabs {tabs} bind:active={activeTab} label="Debug sections" idPrefix="debug" />

	<div class="mt-4">
		{#if activeTab === 'details'}
			<div
				id="debug-panel-details"
				role="tabpanel"
				aria-labelledby="debug-tab-details"
				class="space-y-4"
			>
				<section class="panel panel-pad">
					<h2 class="panel-title">Device details</h2>
					<div class="mt-4 grid gap-x-8 sm:grid-cols-2">
						<div class="row first:border-t-0 sm:first:border-t">
							<span class="row-label">Firmware</span>
							<span class="row-value">{infoReady && systemInfo.version ? systemInfo.version : 'Loading…'}</span>
						</div>
						<div class="row first:border-t-0 sm:first:border-t">
							<span class="row-label">UI</span>
							<span class="row-value">{version}</span>
						</div>
						<div class="row">
							<span class="row-label">Device name</span>
							<span class="row-value truncate">{infoReady ? systemInfo.deviceName || 'N/A' : 'Loading…'}</span>
						</div>
						<div class="row">
							<span class="row-label">Uptime</span>
							<span class="row-value">{metricsReady ? formatUptime(systemInfo.uptime) : 'Loading…'}</span>
						</div>
						<div class="row">
							<span class="row-label">Free heap</span>
							<span class="row-value">{metricsReady ? formatBytes(systemInfo.free_heap) : 'Loading…'}</span>
						</div>
						<div class="row">
							<span class="row-label">Wi-Fi SSID</span>
							<span class="row-value truncate">{infoReady ? systemInfo.wifi_ssid || 'N/A' : 'Loading…'}</span>
						</div>
						{#if !systemInfo.eth_enabled}
							<div class="row">
								<span class="row-label">Wi-Fi RSSI</span>
								<span class="row-value">
									{metricsReady ? `${systemInfo.wifi_rssi} dBm · ${wifiSignal}` : 'Loading…'}
								</span>
							</div>
						{/if}
						<div class="row">
							<span class="row-label">Ethernet</span>
							<span class="row-value">
								{infoReady ? (systemInfo.eth_enabled ? 'Enabled' : 'Disabled') : 'Loading…'}
							</span>
						</div>
						<div class="row">
							<span class="row-label">NFC module</span>
							<span class="row-value">{nfcValue}</span>
						</div>
						<div class="row">
							<span class="row-label">MQTT broker</span>
							<span class="row-value">
								{metricsReady ? (systemInfo.mqtt_connected ? 'Connected' : 'Disconnected') : 'Loading…'}
							</span>
						</div>
					</div>
				</section>
			</div>
		{:else if activeTab === 'lock'}
			<div
				id="debug-panel-lock"
				role="tabpanel"
				aria-labelledby="debug-tab-lock"
				class="space-y-4"
			>
				<EqivaBoltTest />
				<EqivaLinkSettings />
			</div>
		{:else if activeTab === 'logs'}
			<div
				id="debug-panel-logs"
				role="tabpanel"
				aria-labelledby="debug-tab-logs"
				class="space-y-4"
			>
				<LogViewer />
			</div>
		{/if}
	</div>
</div>
