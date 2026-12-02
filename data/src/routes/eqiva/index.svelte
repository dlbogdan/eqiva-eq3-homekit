<script lang="ts">
	import EqivaPairing from '$lib/components/EqivaPairing.svelte';
	import JoinedBoard from '$lib/components/JoinedBoard.svelte';

	// The captive portal lands here with ?joined=1 after the board joins the home
	// network. Read once, at load: JoinedBoard strips the marker immediately, so
	// reloading this page cannot reboot the board a second time.
	const justJoined = new URLSearchParams(window.location.search).get('joined') === '1';
</script>

<div class="flex flex-col gap-4">
	{#if justJoined}
		<JoinedBoard />
	{/if}
	<EqivaPairing />
</div>
