<script lang="ts">
	import { onMount } from 'svelte';
	import type { HKInfo } from '$lib/types/api';
	import { isMetricsReady, isSysinfoReady, systemInfo } from '$lib/stores/system.svelte.js';
	import { eqivaStatusState, refreshEqivaStatus } from '$lib/stores/eqivaStatus.svelte';
	import { calculateWifiSignal } from '$lib/utils/wifi.js';
	import { presentLock } from '$lib/utils/lockState';
	import Icon from './Icon.svelte';
	import LockArt from './LockArt.svelte';
	import UiIcon from './UiIcon.svelte';
	import RouteError from './RouteError.svelte';
	import { p } from 'sv-router/generated';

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

	const lockStatus = $derived(eqivaStatusState.status);
	const lockError = $derived(eqivaStatusState.error);
	const lockView = $derived.by(() => {
		if (lockStatus) return presentLock(lockStatus);
		if (lockError) {
			return {
				art: 'unknown' as const,
				label: 'Board unavailable',
				tone: 'error' as const,
				pending: false,
				target: ''
			};
		}
		return presentLock(null);
	});
	const lockTone = $derived(
		lockView.tone === 'accent'
			? 'text-primary'
			: lockView.tone === 'warn'
				? 'text-warn'
				: lockView.tone === 'error'
					? 'text-bad'
					: 'text-muted'
	);
	const lockDetail = $derived.by(() => {
		if (!lockStatus) return lockError ? 'Status unavailable' : 'Reading lock status…';
		if (lockView.pending) {
			const verb = lockStatus.inMotion ? 'Moving' : 'Waiting';
			return lockView.target ? `${verb} → ${lockView.target.toLowerCase()}` : `${verb} for lock`;
		}
		if (lockStatus.calibrationNeeded) return 'Calibration needed';
		if (!lockStatus.registered) {
			return lockStatus.pendingPairing ? 'Pairing pending' : 'Not registered';
		}
		if (lockStatus.credentialSuspect) return 'Credential rejected';
		const age =
			lockStatus.verifiedAgeMs === undefined
				? ''
				: `${Math.round(lockStatus.verifiedAgeMs / 1000)} s ago`;
		return age ? `Registered · Verified ${age}` : 'Registered';
	});

	onMount(() => {
		void refreshEqivaStatus();
		const timer = setInterval(() => {
			if (document.hidden || !eqivaStatusState.status?.registered) return;
			void refreshEqivaStatus();
		}, 5000);
		const onVisibility = () => {
			if (!document.hidden && eqivaStatusState.status?.registered) void refreshEqivaStatus();
		};
		document.addEventListener('visibilitychange', onVisibility);
		return () => {
			clearInterval(timer);
			document.removeEventListener('visibilitychange', onVisibility);
		};
	});
</script>

<div class="page">
	<div class="page-head">
		<h1 class="page-title">Overview</h1>
	</div>

	{#if error && !hkInfo}
		<div class="mb-4"><RouteError {error} /></div>
	{/if}

	<section class="panel panel-pad" aria-labelledby="connections-title">
		<h2 id="connections-title" class="panel-title">Connections</h2>
		<div class="mt-2">
			<div class="flex items-center gap-3 py-3">
				<span class="shrink-0 {lockTone}">
					<LockArt state={lockView.art} size={22} />
				</span>
				<div class="min-w-0 flex-1">
					<div class="text-[13px] font-medium">Lock</div>
					<div class="truncate text-xs text-muted">{lockDetail}</div>
				</div>
				<span class="shrink-0 text-xs {lockTone}">{lockView.label}</span>
			</div>

			{#if systemInfo.eth_enabled}
					<div class="flex items-center gap-3 border-t border-line py-3">
						<UiIcon name="ethernet" size={20} class="text-muted" />
						<div class="min-w-0 flex-1">
							<div class="text-[13px] font-medium">Ethernet</div>
							<div class="text-xs text-muted">Interface configured</div>
						</div>
						<span class="text-xs text-muted">{infoReady ? 'Enabled' : 'Checking…'}</span>
					</div>
				{:else}
					<div class="flex items-center gap-3 border-t border-line py-3">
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

	{#if error && hkInfo}
		<div class="alert alert-warning mt-4" role="alert">Apple Home data unavailable: {error}</div>
	{/if}
</div>
