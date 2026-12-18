<script lang="ts">
	import '@/app.css';
	import { onMount, onDestroy } from 'svelte';
	import { getLoadingState, systemInfo, updateSystemInfo } from '$lib/stores/system.svelte.js';
	import { initTheme, logoSrc } from '$lib/stores/theme.svelte.js';
	import { setupHandoff } from '$lib/stores/setupHandoff.svelte';
	import SetupHandoff from '$lib/components/SetupHandoff.svelte';
	import ws, { type WebSocketEvent } from '$lib/services/ws.js';
	import Logo from '$lib/assets/favicon.png';
	import NavigationMenu from '$lib/components/NavigationMenu.svelte';
	import Notification from '$lib/components/Notification.svelte';
	import Icon from '$lib/components/Icon.svelte';
	import { websocketState } from '$lib/stores/websocket.svelte';
	import type { LogEntry } from '$lib/types/api';
	import { logIdIncrement, logs } from '$lib/stores/logs.svelte';
	import { route } from 'sv-router/generated';

	let { children } = $props();
	let drawerOpen = $state(false);
	let unsubscribeMessages: (() => void) | null = null;

	// The stripped surface: no navigation, no WebSocket. It serves the captive portal
	// page, and it also serves the app while the Wi-Fi hand-over is running - over the
	// board's access point the pages the navigation links to are not served at all, so
	// offering them mid-hand-over is offering a dead link.
	const isSetupSurface = $derived(
		route.pathname.startsWith('/captive-portal') || setupHandoff.phase !== 'idle'
	);

	/** Validate and append a single log entry from the WebSocket stream. */
	function pushLog(data: any) {
		const log: LogEntry = {
			id: Date.now() + logIdIncrement(),
			localts: new Date().toISOString(),
			expanded: false,
			...data
		};

		if (log.msg && log.level) {
			logs.push(log);
		} else {
			console.warn('Invalid log message structure:', data);
		}
	}

	onMount(() => {
		initTheme();

		if (isSetupSurface) return;

		if (ws) {
			ws.connect();

			unsubscribeMessages = ws.on((event: WebSocketEvent<any>) => {
				if (event.type === 'message') {
					const data = event.data;
					if (data.type === 'sysinfo' || data.type === 'metrics') {
						updateSystemInfo(data);
					}
					if (data.type === 'logs' && Array.isArray(data.entries)) {
						// Batched frame: one WS frame carrying multiple log entries.
						for (const entry of data.entries) {
							if (entry.type === 'log') {
								pushLog(entry);
							}
						}
					} else if (data.type === 'log') {
						pushLog(data);
					}
				}
			});
		}
	});

	onDestroy(() => {
		if (unsubscribeMessages) {
			unsubscribeMessages();
		}
	});
</script>

<svelte:head>
	<link rel="icon" href={logoSrc()} type="image/svg+xml" />
	<link rel="apple-touch-icon" href={Logo} />
	<title>HomeKey-ESP32</title>
</svelte:head>

{#if isSetupSurface}
	<!-- Minimal surface: no navbar, no WebSocket. It carries the captive portal page, and
	     it carries the Wi-Fi hand-over in place of whatever page was asked for - the
	     hand-over was reached over the board's access point, and the pages it would
	     otherwise render cannot be served from there. -->
	{#if setupHandoff.phase !== 'idle'}
		<div class="flex min-h-dvh items-center justify-center bg-base-100 p-4">
			<div class="panel w-full max-w-md px-5 py-4">
				<SetupHandoff />
			</div>
		</div>
	{:else}
		{@render children()}
	{/if}
{:else}
	<!-- Normal App Layout -->
	<div class="flex h-dvh overflow-hidden bg-base-100">
		<!-- Desktop sidebar -->
		<aside class="hidden w-60 shrink-0 border-r border-line lg:flex lg:flex-col">
			<NavigationMenu id="main-navigation" />
		</aside>

		<div class="flex min-w-0 flex-1 flex-col">
			<!-- Mobile Navbar -->
			<header class="flex items-center justify-between gap-3 border-b border-line bg-base-200 px-4 py-3 lg:hidden">
				<button
					type="button"
					class="btn btn-ghost btn-sm btn-square"
					onclick={() => (drawerOpen = true)}
					aria-label="Menu"
					aria-expanded={drawerOpen}
				>
					<Icon name="menu" size={20} />
				</button>
				<div class="flex min-w-0 flex-1 items-center justify-between gap-2">
					<span class="truncate text-sm font-bold">
						{#if !systemInfo.deviceName}
							<span class="skeleton h-5 w-28"></span>
						{:else}
							{systemInfo.deviceName}
						{/if}
					</span>
					<div class="flex shrink-0 items-center gap-1.5">
						<span
							class="size-2 rounded-full {websocketState.connected
								? 'bg-ok'
								: websocketState.state === 'reconnecting'
									? 'bg-warn'
									: 'bg-bad'}"
						></span>
						<span
							class="text-[11px] {websocketState.connected
								? 'text-ok'
								: websocketState.state === 'reconnecting'
									? 'text-warn'
									: 'text-bad'}"
						>
							{websocketState.state === 'open'
								? 'Online'
								: websocketState.state === 'reconnecting'
									? 'Reconnecting'
									: 'Offline'}
						</span>
					</div>
				</div>
			</header>

			<!-- Content -->
			<main id="main-content" class="min-h-0 flex-1 overflow-y-auto">
				{#if getLoadingState()}
					<div class="flex h-full items-center justify-center">
						<span class="loading-spinner loading-lg" aria-label="Loading"></span>
					</div>
				{:else}
					{@render children()}
				{/if}
			</main>
		</div>
	</div>

	<!-- Mobile drawer -->
	{#if drawerOpen}
		<div class="fixed inset-0 z-50 lg:hidden">
			<button
				type="button"
				class="absolute inset-0 bg-black/45"
				onclick={() => (drawerOpen = false)}
				aria-label="Close sidebar"
			></button>
			<aside class="absolute left-0 top-0 h-full w-64 max-w-[85vw] border-r border-line shadow-xl">
				<NavigationMenu onClose={() => (drawerOpen = false)} id="mobile-navigation" />
			</aside>
		</div>
	{/if}

	<!-- Global Notifications -->
	<Notification />
{/if}
