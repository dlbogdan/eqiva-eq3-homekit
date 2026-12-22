<script lang="ts">
	import { onMount, onDestroy } from 'svelte';
	import { blockNavigation } from 'sv-router';
	import { getLoadingState, isSysinfoReady, systemInfo, updateSystemInfo } from '$lib/stores/system.svelte.js';
	import { initTheme } from '$lib/stores/theme.svelte.js';
	import { setupHandoff } from '$lib/stores/setupHandoff.svelte';
	import { dirtyGuard, setPageDirty } from '$lib/stores/dirtyGuard.svelte';
	import { confirm } from '$lib/stores/confirm.svelte';
	import ConfirmDialog from '$lib/components/ConfirmDialog.svelte';
	import SetupHandoff from '$lib/components/SetupHandoff.svelte';
	import ws, { type WebSocketEvent } from '$lib/services/ws.js';
	import Logo from '$lib/assets/favicon.png';
	import NavigationMenu from '$lib/components/NavigationMenu.svelte';
	import Notification from '$lib/components/Notification.svelte';
	import Icon from '$lib/components/Icon.svelte';
	import { connectionClass, connectionLabel, websocketState } from '$lib/stores/websocket.svelte';
	import type { LogEntry } from '$lib/types/api';
	import { logIdIncrement, logs } from '$lib/stores/logs.svelte';
	import { route } from 'sv-router/generated';

	const pageTitles: Record<string, string> = {
		'/': 'Overview',
		'/eqiva': 'Lock',
		'/keypad': 'Keypad',
		'/homekit': 'Apple Home',
		'/mqtt': 'MQTT',
		'/hardware': 'Peripherals',
		'/triggers': 'Indicators & Triggers',
		'/system': 'Settings',
		'/ota': 'Updates',
		'/debug': 'Debug'
	};

	let { children } = $props();
	let drawerOpen = $state(false);
	let menuButton = $state<HTMLButtonElement | null>(null);
	let drawerEl = $state<HTMLElement | null>(null);
	let unsubscribeMessages: (() => void) | null = null;

	// The stripped surface: no navigation, no WebSocket. It serves the captive portal
	// page, and it also serves the app while the Wi-Fi hand-over is running - over the
	// board's access point the pages the navigation links to are not served at all, so
	// offering them mid-hand-over is offering a dead link.
	const isSetupSurface = $derived(
		route.pathname.startsWith('/captive-portal') || setupHandoff.phase !== 'idle'
	);

	const pageTitle = $derived(pageTitles[route.pathname] ?? 'Overview');
	const deviceLabel = $derived(systemInfo.deviceName || 'HomeKey-ESP32');
	const showDeviceSkeleton = $derived(
		!isSysinfoReady() &&
			(websocketState.state === 'connecting' || websocketState.state === 'reconnecting')
	);
	const connLabel = $derived(connectionLabel());
	const connClass = $derived(connectionClass());

	// Confirm before leaving a config form with unsaved changes (links, back/forward,
	// reload and tab close). blockNavigation returns false to cancel the navigation.
	$effect(() => {
		if (!dirtyGuard.dirty || isSetupSurface) return;
		return blockNavigation({
			beforeUnload: () => false,
			async onNavigate() {
				return await confirm({
					title: 'Discard unsaved changes?',
					message: 'This page has changes that have not been saved. Leaving now will discard them.',
					confirmLabel: 'Discard changes',
					cancelLabel: 'Stay on page',
					danger: true
				});
			}
		});
	});

	// Modal drawer: move focus in, trap Tab, close on Escape, restore focus on close.
	$effect(() => {
		if (!drawerOpen) return;
		const previous = document.activeElement instanceof HTMLElement ? document.activeElement : null;
		const main = document.getElementById('main-content');
		if (main) main.inert = true;
		queueMicrotask(() => drawerEl?.querySelector<HTMLElement>('a, button')?.focus());
		const onKeydown = (event: KeyboardEvent) => {
			if (event.key === 'Escape') {
				event.preventDefault();
				drawerOpen = false;
				return;
			}
			if (event.key !== 'Tab' || !drawerEl) return;
			const focusable = Array.from(
				drawerEl.querySelectorAll<HTMLElement>('a[href], button:not([disabled])')
			).filter((el) => el.offsetParent !== null);
			if (focusable.length === 0) return;
			const first = focusable[0];
			const last = focusable[focusable.length - 1];
			if (event.shiftKey && document.activeElement === first) {
				event.preventDefault();
				last.focus();
			} else if (!event.shiftKey && document.activeElement === last) {
				event.preventDefault();
				first.focus();
			}
		};
		document.addEventListener('keydown', onKeydown);
		return () => {
			document.removeEventListener('keydown', onKeydown);
			if (main) main.inert = false;
			(previous === menuButton ? menuButton : previous)?.focus?.();
		};
	});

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
		setPageDirty(false);
		if (unsubscribeMessages) {
			unsubscribeMessages();
		}
	});
</script>

<svelte:head>
	<link rel="apple-touch-icon" href={Logo} />
	<title>{isSetupSurface ? 'Device Configuration' : pageTitle} · {isSetupSurface ? 'HomeKey-ESP32' : deviceLabel}</title>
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
	<a href="#main-content" class="skip-link">Skip to main content</a>

	<!-- Normal App Layout -->
	<div class="flex h-dvh overflow-hidden bg-base-100">
		<!-- Desktop sidebar -->
		<aside class="hidden w-[216px] shrink-0 border-r border-line lg:flex lg:flex-col">
			<NavigationMenu />
		</aside>

		<div class="flex min-w-0 flex-1 flex-col">
			<!-- Mobile Navbar -->
			<header class="flex items-center justify-between gap-2 border-b border-line bg-base-200 px-3 py-2 lg:hidden">
				<button
					bind:this={menuButton}
					type="button"
					class="btn btn-ghost btn-square"
					onclick={() => (drawerOpen = true)}
					aria-label="Menu"
					aria-expanded={drawerOpen}
					aria-controls="mobile-navigation"
				>
					<Icon name="menu" size={20} />
				</button>
				<div class="flex min-w-0 flex-1 items-center justify-between gap-2">
					<span class="truncate text-sm font-semibold">
						{#if showDeviceSkeleton}
							<span class="skeleton h-5 w-28"></span>
						{:else}
							{deviceLabel}
						{/if}
					</span>
					<div class="flex shrink-0 items-center gap-1.5" title={connLabel}>
						<span class="size-2 rounded-full {connClass.split(' ')[0]}"></span>
						<span class="text-[11.5px] {connClass.split(' ')[1]}">{connLabel}</span>
					</div>
				</div>
			</header>

			<!-- Content -->
			<main id="main-content" tabindex="-1" class="min-h-0 flex-1 overflow-y-auto">
				{#if getLoadingState()}
					<div class="flex h-full items-center justify-center">
						<span class="loading-spinner loading-lg" role="status" aria-label="Loading"></span>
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
				tabindex="-1"
				onclick={() => (drawerOpen = false)}
				aria-label="Close sidebar"
			></button>
			<div
				bind:this={drawerEl}
				id="mobile-navigation"
				role="dialog"
				aria-modal="true"
				aria-label="Navigation menu"
				tabindex="-1"
				class="absolute left-0 top-0 h-full w-64 max-w-[85vw] border-r border-line bg-base-200 shadow-xl"
			>
				<NavigationMenu onClose={() => (drawerOpen = false)} />
			</div>
		</div>
	{/if}

	<!-- Global Notifications and confirmations -->
	<Notification />
	<ConfirmDialog />
{/if}
