<script lang="ts">
	import type { HKInfo } from '$lib/types/api';
	import { isMetricsReady, isSysinfoReady, systemInfo } from '$lib/stores/system.svelte.js';
	import { calculateWifiSignal } from '$lib/utils/wifi.js';
	import EqivaBoltTest from './EqivaBoltTest.svelte';
	import Icon from './Icon.svelte';
	import UiIcon from './UiIcon.svelte';
	import RouteError from './RouteError.svelte';
	import { p } from 'sv-router/generated';

	const version: string = __DEV__ ? 'dev' : __VERSION__;

	let { hkInfo = null, error = null }: { hkInfo?: HKInfo | null; error?: string | null } = $props();

	const metricsReady = $derived(isMetricsReady());
	const infoReady = $derived(isSysinfoReady());
	const wifiSignal = $derived(calculateWifiSignal(systemInfo?.wifi_rssi));

	const wifiIcon = $derived.by(() => {
		if (!metricsReady) return 'signal-unknown';
		if (wifiSignal === 'Unknown') return 'signal-unknown';
		if (systemInfo.wifi_rssi >= -50) return 'signal-4';
		if (systemInfo.wifi_rssi >= -60) return 'signal-3';
		if (systemInfo.wifi_rssi >= -70) return 'signal-2';
		if (systemInfo.wifi_rssi >= -90) return 'signal-1';
		return 'signal-0';
	});
	const wifiTone = $derived(
		!metricsReady || wifiSignal === 'Unknown' || wifiSignal === 'Poor'
			? 'text-muted'
			: wifiSignal === 'Fair'
				? 'text-warn'
				: 'text-primary'
	);

	const nfcValue = $derived(
		!metricsReady
			? 'Checking…'
			: systemInfo.nfc_reader_type === 3
				? 'Not configured'
				: systemInfo.nfc_connected
					? 'Ready'
					: 'Disconnected'
	);
	const nfcTone = $derived(
		!metricsReady || systemInfo.nfc_reader_type === 3
			? 'text-muted'
			: systemInfo.nfc_connected
				? 'text-ok'
				: 'text-bad'
	);
	const mqttTone = $derived(
		!metricsReady ? 'text-muted' : systemInfo.mqtt_connected ? 'text-ok' : 'text-bad'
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
		<h1 class="page-title">Overview</h1>
	</div>

	{#if error && !hkInfo}
		<div class="mb-4"><RouteError {error} /></div>
	{/if}

	<div class="grid items-start gap-4 lg:grid-cols-[minmax(0,2fr)_minmax(260px,1fr)]">
		<EqivaBoltTest compact />

		<section class="panel panel-pad" aria-labelledby="connections-title">
			<h2 id="connections-title" class="panel-title">Connections</h2>
			<div class="mt-2">
				{#if systemInfo.eth_enabled}
					<div class="flex items-center gap-3 py-3">
						<UiIcon name="ethernet" size={20} class="text-muted" />
						<div class="min-w-0 flex-1">
							<div class="text-[13px] font-medium">Ethernet</div>
							<div class="text-xs text-muted">Interface configured</div>
						</div>
						<span class="text-xs text-muted">{infoReady ? 'Enabled' : 'Checking…'}</span>
					</div>
				{:else}
					<div class="flex items-center gap-3 py-3">
						<UiIcon name={wifiIcon} size={20} class={wifiTone} />
						<div class="min-w-0 flex-1">
							<div class="text-[13px] font-medium">Wi-Fi</div>
							<div class="truncate text-xs text-muted">
								{infoReady ? systemInfo.wifi_ssid || 'Not configured' : 'Checking…'}
							</div>
						</div>
						<span class="shrink-0 text-xs {wifiTone}">
							{metricsReady ? wifiSignal : 'Checking…'}
						</span>
					</div>
				{/if}

				<div class="flex items-center gap-3 border-t border-line py-3">
					<UiIcon name="nfc" size={20} class={nfcTone} />
					<div class="min-w-0 flex-1">
						<div class="text-[13px] font-medium">NFC reader</div>
						<div class="text-xs text-muted">{metricsReady ? 'HomeKey reader' : 'Reading device…'}</div>
					</div>
					<span class="shrink-0 text-xs {nfcTone}">{nfcValue}</span>
				</div>

				<div class="flex items-center gap-3 border-t border-line py-3">
					<Icon name="mqtt" size={20} class={mqttTone} />
					<div class="min-w-0 flex-1">
						<div class="text-[13px] font-medium">MQTT</div>
						<div class="text-xs text-muted">Home Assistant</div>
					</div>
					<span class="shrink-0 text-xs {mqttTone}">
						{metricsReady ? (systemInfo.mqtt_connected ? 'Connected' : 'Disconnected') : 'Checking…'}
					</span>
				</div>
			</div>

			<div class="mt-3 flex flex-wrap gap-1 border-t border-line pt-3">
				<a class="nav-link !w-auto !px-2 !text-xs" href={p('/homekit')}>
					Apple Home
					<UiIcon name="arrow-right" size={15} />
				</a>
				<a class="nav-link !w-auto !px-2 !text-xs" href={p('/system')}>
					Settings
					<UiIcon name="arrow-right" size={15} />
				</a>
			</div>
		</section>
	</div>

	{#if error && hkInfo}
		<div class="alert alert-warning mt-4" role="alert">Apple Home data unavailable: {error}</div>
	{/if}

	<details class="disclosure mt-4">
		<summary>Device details</summary>
		<div class="disclosure-body grid gap-x-8 sm:grid-cols-2">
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
	</details>
</div>
