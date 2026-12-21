<script lang="ts">
	import EqivaBoltTest from '$lib/components/EqivaBoltTest.svelte';
	import EqivaPairing from '$lib/components/EqivaPairing.svelte';
	import EqivaLinkSettings from '$lib/components/EqivaLinkSettings.svelte';
	import ResetLockCard from '$lib/components/ResetLockCard.svelte';
</script>

<div class="page">
	<div class="page-head">
		<div>
			<h1 class="page-title">Lock</h1>
			<p class="page-sub">Control the bolt, register a Key Card, and tune how the board talks to the lock.</p>
		</div>
	</div>

	<div class="grid items-start gap-4 lg:grid-cols-2">
		<div class="flex flex-col gap-4">
			<EqivaBoltTest />
			<EqivaLinkSettings />
		</div>
		<div class="flex flex-col gap-4">
			<EqivaPairing />
		</div>
		<div class="lg:col-span-2">
			<ResetLockCard />
		</div>
	</div>
</div>
