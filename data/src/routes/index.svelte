<script>
	import HKInfo from '$lib/components/HKInfo.svelte';
	import SetupHandoff from '$lib/components/SetupHandoff.svelte';
	import { setupHandoff } from '$lib/stores/setupHandoff.svelte';
	import { route } from 'sv-router/generated';
</script>

{#if setupHandoff.phase !== 'idle'}
	<!-- The app, doing the last step of Wi-Fi setup in the page it is already in: it has
	     asked the board to close its access point and is following the board onto the
	     home network. Deliberately not a separate landing page - the sequence of
	     captive window, waiting page, app was one screen too many, and a waiting page
	     inside iOS's captive window can end up stranded with no network. -->
	<div class="card bg-base-200 shadow-xl border border-base-300">
		<div class="card-body gap-3">
			<h2 class="card-title">Setup continues on your network.</h2>
			<SetupHandoff />
		</div>
	</div>
{:else}
	<HKInfo hkInfo={route.meta.homeData?.hkInfo} error={route.meta.homeData?.error} />
{/if}
