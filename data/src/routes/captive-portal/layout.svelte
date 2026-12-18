<script lang="ts">
	import '@/app.css';
	let { children } = $props();
</script>

<svelte:head>
	<title>Device Configuration - HomeKey-ESP32</title>
</svelte:head>

<div class="flex min-h-dvh flex-col bg-base-100">
	<header class="border-b border-line bg-base-200 px-4 py-4">
		<div class="mx-auto flex max-w-md flex-col items-center gap-1">
			<div class="flex items-center gap-2">
				<span class="text-lg font-bold">HomeKey-ESP32</span>
				<span class="badge badge-info">Setup</span>
			</div>
			<span class="text-sm text-muted">Device Configuration</span>
		</div>
	</header>

	<main class="flex flex-1 items-center justify-center p-4">
		<div class="w-full max-w-md">
			{@render children()}
		</div>
	</main>

	<footer class="border-t border-line bg-base-200 px-4 py-4 text-center">
		<p class="text-xs text-muted">Configure your device to connect to your network</p>
	</footer>
</div>
