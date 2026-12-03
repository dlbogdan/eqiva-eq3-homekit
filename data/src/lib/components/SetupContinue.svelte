<script lang="ts">
	import { onMount } from 'svelte';

	// The address the board answers on once it is an ordinary station on the home
	// network, and the readiness probe on that same address. The probe, not a clock,
	// is what decides when this page moves: the access point has to close, the phone
	// has to rejoin the home network, and the board has to come back from its restart
	// with its web server listening.
	let { boardUrl, readyUrl }: { boardUrl: string; readyUrl: string } = $props();

	onMount(() => {
		let retry: ReturnType<typeof setTimeout>;
		let active = true;
		let waitedMs = 0;

		async function openWhenReady() {
			try {
				const response = await fetch(readyUrl, {
					cache: 'no-store',
					credentials: 'omit',
					redirect: 'error',
					signal: AbortSignal.timeout(2500),
				});
				if (active && response.status === 204) {
					window.location.replace(boardUrl);
					return;
				}
			} catch {
				// The board is restarting, or the phone has not left the setup access
				// point yet: the address is not reachable this second, and the next
				// attempt says so.
			}
			if (!active) return;
			waitedMs += 1000;
			if (waitedMs >= 30000) {
				gaveUp = true;
				return;
			}
			retry = setTimeout(openWhenReady, 1000);
		}

		void openWhenReady();
		return () => {
			active = false;
			clearTimeout(retry);
		};
	});

	let gaveUp = $state(false);
</script>

{#if gaveUp}
	<p role="alert">
		The board is not answering at <span class="font-mono select-all">{boardUrl}</span> yet.
		Open it in Safari when it does.
	</p>
{:else}
	<p role="status">Opening main setup when the board is ready.</p>
{/if}
<a class="link link-primary" href={boardUrl}>Open main setup</a>
