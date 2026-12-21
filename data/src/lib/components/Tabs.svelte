<script lang="ts">
	interface Tab {
		id: string;
		label: string;
	}

	let {
		tabs,
		active = $bindable(),
		label,
		idPrefix
	}: { tabs: readonly Tab[]; active: string; label: string; idPrefix: string } = $props();

	function onKeydown(event: KeyboardEvent, index: number) {
		const last = tabs.length - 1;
		let next = -1;
		if (event.key === 'ArrowRight') next = index === last ? 0 : index + 1;
		else if (event.key === 'ArrowLeft') next = index === 0 ? last : index - 1;
		else if (event.key === 'Home') next = 0;
		else if (event.key === 'End') next = last;
		if (next < 0) return;
		event.preventDefault();
		active = tabs[next].id;
		const list = (event.currentTarget as HTMLElement).parentElement;
		(list?.querySelectorAll<HTMLButtonElement>('[role="tab"]')?.[next])?.focus();
	}
</script>

<div class="tabs" role="tablist" aria-label={label}>
	{#each tabs as tab, index (tab.id)}
		<button
			type="button"
			role="tab"
			id="{idPrefix}-tab-{tab.id}"
			aria-selected={active === tab.id}
			aria-controls="{idPrefix}-panel-{tab.id}"
			tabindex={active === tab.id ? 0 : -1}
			class="tab"
			onclick={() => (active = tab.id)}
			onkeydown={(event) => onKeydown(event, index)}
		>
			{tab.label}
		</button>
	{/each}
</div>
