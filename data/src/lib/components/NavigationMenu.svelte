<script lang="ts">
	import { onMount } from 'svelte';
	import { getCurrentTheme, toggleTheme, initTheme } from '$lib/stores/theme.svelte.js';
	import Logo from '$lib/assets/favicon.png';
	import { connectionClass, connectionLabel, websocketState } from '$lib/stores/websocket.svelte';
	import { p } from 'sv-router/generated';
	import { isActiveLink } from 'sv-router';
	import { isSysinfoReady, systemInfo } from '$lib/stores/system.svelte';
	import Icon from './Icon.svelte';

	let { onClose = () => {} }: { onClose?: () => void } = $props();

	onMount(() => {
		initTheme();
	});

	const groups = [
		{
			label: 'Door',
			items: [
				{ href: '/eqiva', label: 'Lock', icon: 'lock' },
				{ href: '/keypad', label: 'Keypad', icon: 'keypad' }
			]
		},
		{
			label: 'Integrations',
			items: [
				{ href: '/homekit', label: 'Apple Home', icon: 'home' },
				{ href: '/mqtt', label: 'MQTT', icon: 'mqtt' }
			]
		},
		{
			label: 'Hardware',
			items: [
				{ href: '/hardware', label: 'Peripherals', icon: 'chip' },
				{ href: '/triggers', label: 'Indicators & Triggers', icon: 'zap' }
			]
		},
		{
			label: 'System',
			items: [
				{ href: '/system', label: 'Settings', icon: 'settings' },
				{ href: '/ota', label: 'Updates', icon: 'update' },
				{ href: '/logs', label: 'Logs', icon: 'logs' }
			]
		}
	] as const;

	const deviceLabel = $derived(systemInfo.deviceName || 'HomeKey-ESP32');
	const showSkeleton = $derived(
		!isSysinfoReady() &&
			(websocketState.state === 'connecting' || websocketState.state === 'reconnecting')
	);
	const statusLabel = $derived(connectionLabel());
	const statusClass = $derived(connectionClass());
</script>

<div class="flex h-full w-full flex-col overflow-hidden bg-base-200 text-base-content">
	<!-- Brand -->
	<div class="hidden lg:flex items-center gap-3 px-4 pt-5 pb-3">
		<div class="flex size-9 items-center justify-center rounded-xl bg-primary/10 p-1.5">
			<img src={Logo} alt="HomeKey-ESP32 logo" class="logo-mark size-6" />
		</div>
		<div class="min-w-0">
			<div class="truncate text-sm font-bold leading-tight">
				{#if showSkeleton}
					<span class="skeleton h-4 w-28"></span>
				{:else}
					{deviceLabel}
				{/if}
			</div>
			<div class="mt-0.5 flex items-center gap-1.5">
				<span class="size-2 rounded-full {statusClass.split(' ')[0]}"></span>
				<span class="text-[11.5px] {statusClass.split(' ')[1]}">
					{statusLabel}
				</span>
			</div>
		</div>
	</div>

	<!-- Mobile brand / close -->
	<div class="flex items-center justify-between border-b border-line px-4 py-3 lg:hidden">
		<div class="flex items-center gap-2.5">
			<img src={Logo} alt="HomeKey-ESP32 logo" class="logo-mark size-5" />
			<span class="text-sm font-bold">{deviceLabel}</span>
		</div>
		<button type="button" class="btn btn-ghost btn-sm btn-square" onclick={onClose} aria-label="Close menu">
			<Icon name="x" size={18} />
		</button>
	</div>

	<!-- Links -->
	<nav class="min-h-0 flex-1 overflow-y-auto px-3 py-2" aria-label="Main navigation">
		<a
			href={p('/')}
			class="nav-link"
			onclick={onClose}
			{@attach isActiveLink({ className: 'nav-active' })}
		>
			<Icon name="overview" />
			<span>Overview</span>
		</a>

		{#each groups as group (group.label)}
			<div class="nav-group-label">{group.label}</div>
			<div class="flex flex-col gap-0.5">
				{#each group.items as item (item.href)}
					<a
						href={p(item.href)}
						class="nav-link"
						onclick={onClose}
						{@attach isActiveLink({ className: 'nav-active' })}
					>
						<Icon name={item.icon} />
						<span>{item.label}</span>
					</a>
				{/each}
			</div>
		{/each}
	</nav>

	<div class="border-t border-line p-3">
		<button type="button" class="nav-link w-full" onclick={toggleTheme}>
			<Icon name={getCurrentTheme() === 'dark' ? 'sun' : 'moon'} />
			<span>{getCurrentTheme() === 'dark' ? 'Switch to light theme' : 'Switch to dark theme'}</span>
		</button>
	</div>
</div>
