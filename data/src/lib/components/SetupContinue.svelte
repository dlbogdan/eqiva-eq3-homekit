<script lang="ts">
	import { onMount } from 'svelte';

	// boardUrl is where the dashboard will live once the board is back as an ordinary
	// station. finishUrl is a path on the page's own origin - the board's setup access
	// point - and passing it means "this page holds the destination, so finish the
	// setup now": that request is the only thing that closes the access point. Leave it
	// empty when the finish already happened elsewhere, as on the portal's continue
	// page, which needs the answer's boardUrl before it can render this component.
	// Relative and same-origin on purpose: this page runs on the access point's own
	// address, and a cross-origin POST from iOS's captive window would be a preflighted
	// request the board does not answer.
	let { boardUrl, finishUrl = '' }: { boardUrl: string; finishUrl?: string } = $props();

	onMount(() => {
		const readyUrl = new URL('/setup/ready', boardUrl);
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
				// The board is restarting or the phone is still switching networks.
			}
			if (!active) return;
			waitedMs += 1000;
			if (waitedMs >= 30000) {
				gaveUp = true;
				return;
			}
			retry = setTimeout(openWhenReady, 1000);
		}

		if (finishUrl) {
			// The hand-off is in this page's hands now, so this is the moment the
			// access point's job is done. The board refuses when it has no
			// home-network address to hand over, and then it deliberately keeps the
			// access point up: without an address there is nowhere to be handed to.
			void fetch(finishUrl, { method: 'POST', credentials: 'same-origin' })
				.then(async (response) => {
					if (!response.ok) {
						const body = await response.json().catch(() => ({}));
						throw new Error(body?.error ?? 'The board refused to finish the setup.');
					}
				})
				.catch((err) => {
					if (active) {
						finishError = err instanceof Error ? err.message : 'The board refused to finish the setup.';
					}
				});
		}

		void openWhenReady();
		return () => {
			active = false;
			clearTimeout(retry);
		};
	});

	let finishError = $state('');
	let gaveUp = $state(false);
</script>

{#if finishError}
	<p role="alert">{finishError}</p>
{:else if gaveUp}
	<p role="alert">
		The board is not answering at <span class="font-mono select-all">{boardUrl}</span> yet.
		Open it in Safari when it does.
	</p>
{:else}
	<p role="status">Opening main setup when the board is ready.</p>
{/if}
<a class="link link-primary" href={boardUrl}>Open main setup</a>
