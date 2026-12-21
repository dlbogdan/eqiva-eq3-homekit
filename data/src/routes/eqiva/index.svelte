<script lang="ts">
	import EqivaBoltTest from '$lib/components/EqivaBoltTest.svelte';
	import EqivaPairing from '$lib/components/EqivaPairing.svelte';
	import EqivaLinkSettings from '$lib/components/EqivaLinkSettings.svelte';
	import { eqivaStatusState } from '$lib/stores/eqivaStatus.svelte';
</script>

<div class="page">
	<div class="page-head">
		<h1 class="page-title">Lock</h1>
	</div>

	<div class="space-y-4">
		<EqivaBoltTest />
		{#if eqivaStatusState.status}
			<EqivaPairing />
			<EqivaLinkSettings />
		{/if}
	</div>
</div>
