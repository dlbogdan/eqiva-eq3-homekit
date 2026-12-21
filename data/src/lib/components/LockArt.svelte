<script lang="ts">
	import type { LockArt as LockArtName } from '$lib/utils/lockState';

	const artwork = import.meta.glob('../assets/ui/lock/*.svg', {
		query: '?raw',
		import: 'default',
		eager: true
	}) as Record<string, string>;

	let {
		state,
		size = 84,
		class: className = ''
	}: { state: LockArtName; size?: number; class?: string } = $props();

	const svg = $derived(artwork[`../assets/ui/lock/${state}.svg`] ?? '');
</script>

<span
	class="ui-svg {className}"
	style:width="{size}px"
	style:height="{size}px"
	aria-hidden="true">{@html svg}</span
>
