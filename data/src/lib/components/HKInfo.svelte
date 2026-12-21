<script lang="ts">
	import type { HKInfo } from '$lib/types/api';
	import { isMetricsReady, isSysinfoReady, systemInfo } from '$lib/stores/system.svelte.js';
	import { calculateWifiSignal } from '$lib/utils/wifi.js';
	import EqivaBoltTest from './EqivaBoltTest.svelte';
	import Icon from './Icon.svelte';
	import RouteError from './RouteError.svelte';
	import { p } from 'sv-router/generated';

	const version: string = __DEV__ ? 'dev' : __VERSION__;

	let { hkInfo = null, error = null }: { hkInfo?: HKInfo | null; error?: string | null } = $props();

	const metricsReady = $derived(isMetricsReady());
	const infoReady = $derived(isSysinfoReady());
	const wifiRssi = $derived(systemInfo?.wifi_rssi);
	const wifiSignal = $derived(calculateWifiSignal(wifiRssi));

	function formatUptime(ms: number): string {
		const s = Math.floor(ms / 1000);
		const d = Math.floor(s / 86400), h = Math.floor((s % 86400) / 3600), m = Math.floor((s % 3600) / 60);
		if (d) return `${d} d ${h} h ${m} m`;
		if (h) return `${h} h ${m} m`;
		if (m) return `${m} m ${s % 60} s`;
		return `${s} s`;
	}

	function formatBytes(bytes: number): string {
		return bytes >= 1048576 ? `${(bytes / 1048576).toFixed(2)} MB` : `${(bytes / 1024).toFixed(1)} KB`;
	}
</script>

<div class="page">
	<div class="page-head">
		<div>
			<h1 class="page-title">Overview</h1>
			<p class="page-sub">Health, lock state, and HomeKey reader summary.</p>
		</div>
	</div>

	{#if error && !hkInfo}
		<div class="mb-4"><RouteError {error} /></div>
	{/if}

	<div class="grid items-start gap-4 lg:grid-cols-2">
		<div class="flex flex-col gap-4">
			<EqivaBoltTest compact />

			<div class="panel panel-pad space-y-4">
				<div class="flex items-start justify-between gap-3">
					<div>
						<h2 class="panel-title">HomeKey reader</h2>
						<p class="panel-sub">Reader identity presented to Apple Home.</p>
					</div>
					<a class="btn btn-sm" href={p('/homekit')}>
						Apple Home
						<Icon name="chevron" size={14} />
					</a>
				</div>

				{#if error}
					<p class="text-xs text-bad" role="alert">Error: {error}</p>
				{/if}

				<div class="grid gap-2">
					<div class="subpanel flex flex-col gap-1 sm:flex-row sm:items-center sm:justify-between">
						<span class="text-[11.5px] text-muted">Reader GID</span>
						<span class="font-mono text-xs break-all sm:text-right">{hkInfo?.group_identifier || 'N/A'}</span>
					</div>
					<div class="subpanel flex flex-col gap-1 sm:flex-row sm:items-center sm:justify-between">
						<span class="text-[11.5px] text-muted">Reader ID</span>
						<span class="font-mono text-xs break-all sm:text-right">{hkInfo?.unique_identifier || 'N/A'}</span>
					</div>
					<div class="subpanel flex items-center justify-between gap-2">
						<span class="text-[11.5px] text-muted">Issuers</span>
						<span class="text-sm font-semibold">{hkInfo?.issuers?.length || 0}</span>
					</div>
				</div>
			</div>
		</div>

		<div class="panel panel-pad">
			<div class="mb-2 flex items-center justify-between gap-2">
				<h2 class="panel-title">System</h2>
				<a class="btn btn-sm" href={p('/system')}>
					Settings
					<Icon name="chevron" size={14} />
				</a>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Version</span>
				<span class="font-medium">{infoReady && systemInfo.version ? systemInfo.version : 'Loading…'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">UI Version</span>
				<span class="font-medium">{version}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Device Name</span>
				<span class="min-w-0 truncate text-right font-medium">{infoReady ? systemInfo.deviceName || 'N/A' : 'Loading…'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Uptime</span>
				<span class="font-medium">{metricsReady ? formatUptime(systemInfo.uptime) : 'Loading…'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Free Heap</span>
				<span class="font-medium">{metricsReady ? formatBytes(systemInfo.free_heap) : 'Loading…'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Wi-Fi SSID</span>
				<span class="min-w-0 truncate text-right font-medium">{infoReady ? systemInfo.wifi_ssid || 'N/A' : 'Loading…'}</span>
			</div>
			{#if !metricsReady || !systemInfo.eth_enabled}
				<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
					<span class="text-muted">Wi-Fi RSSI</span>
					<span class="font-medium">
						{metricsReady ? `${wifiRssi} dBm (${wifiSignal})` : 'Loading…'}
					</span>
				</div>
			{/if}
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Ethernet enabled</span>
				<span class="font-medium">{metricsReady || infoReady ? (systemInfo.eth_enabled ? 'Yes' : 'No') : 'Loading…'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">NFC Module</span>
				<!-- With no reader configured, "Disconnected" reads like a fault:
				     nothing is wired and nothing is being polled. -->
				<span class="font-medium">
					{#if !metricsReady}
						Loading…
					{:else if systemInfo.nfc_reader_type === 3}
						Not configured
					{:else}
						{systemInfo.nfc_connected ? 'Connected' : 'Disconnected'}
					{/if}
				</span>
			</div>
			<div class="flex items-center justify-between gap-3 py-2 text-sm">
				<span class="text-muted">MQTT broker</span>
				<span class="font-medium" class:text-ok={metricsReady && systemInfo.mqtt_connected}>
					{metricsReady ? (systemInfo.mqtt_connected ? 'Connected' : 'Disconnected') : 'Loading…'}
				</span>
			</div>
		</div>
	</div>
</div>
