<script lang="ts">
	let { spiNumBuses = 1, selectedBus = 1 } = $props<{
		spiNumBuses: number;
		selectedBus: number;
	}>();
</script>

<div class="alert alert-warning" role="alert">
	<span class="mt-0.5 shrink-0 font-semibold">!</span>
	<span class="text-xs leading-relaxed">
		Note: {spiNumBuses == 1 ? 'Only one SPI bus available' : 'Two SPI buses available'} and Ethernet is assigned to the
		{selectedBus === 1 ? 'first (SPI2) bus.' : 'second (SPI3) bus.'}
		<br />
		Ensure the NFC pins {selectedBus === 1 ? '(except CS/SS) match' : 'do not conflict with'}
		the Ethernet pins as they will {selectedBus === 1
			? 'share the same bus.'
			: 'be initialized on separate buses.'}
	</span>
</div>
