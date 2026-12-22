<script lang="ts">
	import EqivaLockStatus from '$lib/components/EqivaLockStatus.svelte';
	import EqivaPairing from '$lib/components/EqivaPairing.svelte';
	import { eqivaStatusState } from '$lib/stores/eqivaStatus.svelte';
</script>

<div class="page">
	<div class="page-head">
		<h1 class="page-title">Lock</h1>
	</div>

	<div class="space-y-4">
		<EqivaLockStatus />
		{#if eqivaStatusState.status}
			<EqivaPairing />
		{/if}
	</div>
</div>
