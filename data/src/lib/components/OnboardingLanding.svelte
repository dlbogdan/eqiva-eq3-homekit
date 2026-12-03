<script lang="ts">
	// Shown in place of the pairing card the moment a registration completes over the
	// board's own setup access point. The board closes that access point and restarts a
	// second later, so everything here has to have arrived with the status answer that
	// triggered this - the page never asks the board for anything again.
	let { boardUrl }: { boardUrl: string } = $props();
</script>

<div class="card bg-base-100 shadow-md">
	<div class="card-body gap-3">
		<h3 class="card-title text-xl justify-center">Lock registered</h3>
		<p class="text-base-content/70 text-sm">
			The board is closing its access point and restarting. Nothing here is fetched
			again, so this page stays readable while it does.
		</p>
		{#if boardUrl}
			<a class="btn btn-primary" href={boardUrl}>Continue on the board</a>
			<div class="text-sm">
				HomeKit pairing and the rest of the settings are on that page. Give the
				board a few seconds to come back, then open
				<span class="font-mono select-all">{boardUrl}</span>
			</div>
			<div class="text-sm">
				Your phone is off the board&rsquo;s access point now, so it reaches that
				address over your own network.
			</div>
		{:else}
			<!-- Deliberately terse. What to do when the board has joined nothing at all,
			     or when a DHCP problem leaves it addressless, is not designed yet. -->
			<div class="alert alert-warning py-2 text-sm">
				<span>
					The board has no address on your network, so there is nothing to open
					yet. Join its access point again and give it a network.
				</span>
			</div>
		{/if}
	</div>
</div>
