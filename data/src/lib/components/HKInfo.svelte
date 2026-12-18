<script lang="ts">
	import type { HKInfo } from '$lib/types/api';
	import { systemInfo } from '$lib/stores/system.svelte.js';
	import { calculateWifiSignal } from '$lib/utils/wifi.js';
	import EqivaBoltTest from './EqivaBoltTest.svelte';
	import Icon from './Icon.svelte';
	import { p } from 'sv-router/generated';

	const version: string = __DEV__ ? 'dev' : __VERSION__;

	let { hkInfo = null, error = null }: { hkInfo?: HKInfo | null; error?: string | null } = $props();

	const wifiRssi = $derived(systemInfo?.wifi_rssi);
	const wifiSignal = $derived.by(() => calculateWifiSignal(wifiRssi));
</script>

<div class="page">
	<div class="page-head">
		<div>
			<h1 class="page-title">Overview</h1>
			<p class="page-sub">Device health, lock state, and HomeKey reader summary.</p>
		</div>
	</div>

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
					<p class="text-xs text-bad">Error: {error}</p>
				{/if}

				<div class="grid gap-2 sm:grid-cols-3">
					<div class="subpanel">
						<div class="text-[11px] text-muted">Reader GID</div>
						<div class="mt-1 font-mono text-xs break-all">{hkInfo?.group_identifier || 'N/A'}</div>
					</div>
					<div class="subpanel">
						<div class="text-[11px] text-muted">Reader ID</div>
						<div class="mt-1 font-mono text-xs break-all">{hkInfo?.unique_identifier || 'N/A'}</div>
					</div>
					<div class="subpanel">
						<div class="text-[11px] text-muted">Issuers</div>
						<div class="mt-1 text-sm font-semibold">{hkInfo?.issuers?.length || 0}</div>
					</div>
				</div>
			</div>
		</div>

		<div class="panel panel-pad space-y-1">
			<h2 class="panel-title mb-2">System</h2>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Version</span>
				<span class="font-medium">{systemInfo?.version || 'N/A'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">UI Version</span>
				<span class="font-medium">{version}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Device Name</span>
				<span class="font-medium">{systemInfo?.deviceName || 'N/A'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Uptime</span>
				<span class="font-medium">{systemInfo?.uptime || 'N/A'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Free Heap</span>
				<span class="font-medium">{systemInfo?.free_heap || 'N/A'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">WiFi SSID</span>
				<span class="font-medium">{systemInfo?.wifi_ssid || 'N/A'}</span>
			</div>
			{#if !systemInfo?.eth_enabled}
				<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
					<span class="text-muted">WiFi RSSI</span>
					<span class="font-medium">{systemInfo?.wifi_rssi || 'N/A'} ({wifiSignal})</span>
				</div>
			{/if}
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">Ethernet enabled</span>
				<span class="font-medium">{systemInfo?.eth_enabled ? 'Yes' : 'No'}</span>
			</div>
			<div class="flex items-center justify-between gap-3 border-b border-line py-2 text-sm">
				<span class="text-muted">NFC Module</span>
				<!-- With no reader configured, "Disconnected" reads like a fault:
				     nothing is wired and nothing is being polled. -->
				<span class="font-medium">
					{systemInfo?.nfc_reader_type === 3
						? 'Not configured'
						: systemInfo?.nfc_connected
							? 'Connected'
							: 'Disconnected'}
				</span>
			</div>
			<div class="flex items-center justify-between gap-3 py-2 text-sm">
				<span class="text-muted">MQTT broker</span>
				<span class="font-medium" class:text-ok={systemInfo?.mqtt_connected}>
					{systemInfo?.mqtt_connected ? 'Connected' : 'Disconnected'}
				</span>
			</div>
		</div>
	</div>
</div>
