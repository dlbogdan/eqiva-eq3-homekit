<script lang="ts">
	let { spiNumBuses = 1, selectedBus = 1 } = $props<{
		spiNumBuses: number;
		selectedBus: number;
	}>();
</script>

<div class="alert alert-warning py-2 text-xs" role="alert">
	<span>
		{spiNumBuses == 1 ? 'One SPI bus' : 'Two SPI buses'}, with Ethernet on
		{selectedBus === 1 ? 'SPI2' : 'SPI3'}. Ensure NFC pins
		{selectedBus === 1 ? '(except CS/SS) match' : 'do not conflict with'} the Ethernet pins.
	</span>
</div>
