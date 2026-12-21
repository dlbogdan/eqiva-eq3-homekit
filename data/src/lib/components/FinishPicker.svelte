<script lang="ts">
	import keyCardSvg from '../assets/ui/illustrations/key-card.svg?raw';
	import Icon from './Icon.svelte';

	let {
		value = $bindable(0),
		disabled = false,
		name = 'hk-finish'
	}: { value: number; disabled?: boolean; name?: string } = $props();

	const finishes = [
		{ value: 0, label: 'Tan', style: 'background:#ddd5cc;color:#3e2723' },
		{ value: 1, label: 'Gold', style: 'background:#e6d1a8;color:#3e2723' },
		{ value: 2, label: 'Silver', style: 'background:#cecece;color:#212121' },
		{ value: 3, label: 'Black', style: 'background:#2a2a2a;color:#ffffff' }
	];
</script>

<div class="grid grid-cols-2 gap-2.5 sm:grid-cols-4" role="radiogroup" aria-label="HomeKey finish">
	{#each finishes as finish (finish.value)}
		<label class="finish-option relative flex min-w-0 flex-col gap-1.5" class:is-disabled={disabled}>
			<input
				type="radio"
				{name}
				bind:group={value}
				value={finish.value}
				{disabled}
				aria-label={finish.label}
			/>
			<span class="finish-swatch" style={finish.style}>
				<span class="ui-svg finish-card">{@html keyCardSvg}</span>
			</span>
			<span class="flex min-h-[18px] items-center gap-1 text-xs font-semibold text-muted">
				{finish.label}
				{#if value === finish.value}<Icon name="check" size={13} />{/if}
			</span>
		</label>
	{/each}
</div>
