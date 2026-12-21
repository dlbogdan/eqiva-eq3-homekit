<script lang="ts">
	import Logo from '$lib/assets/favicon.png';
	let { children } = $props();
</script>

<div class="flex min-h-dvh flex-col bg-base-100">
	<header class="px-4 pb-3 pt-5">
		<div class="mx-auto flex max-w-md items-center gap-2.5">
			<img src={Logo} alt="" class="logo-mark size-5" />
			<span class="text-sm font-semibold">HomeKey-ESP32</span>
			<span class="badge badge-info">Setup</span>
		</div>
	</header>

	<main class="flex flex-1 justify-center px-4 pb-10 pt-2">
		<div class="w-full max-w-md">
			{@render children()}
		</div>
	</main>
</div>
