<script lang="ts">
	let {
		dirty,
		note = 'Saving restarts the device to apply the new configuration.',
		submitLabel = 'Save & reboot',
		onReset
	}: {
		dirty: boolean;
		note?: string;
		submitLabel?: string;
		onReset?: () => void;
	} = $props();
</script>

<div class="save-bar">
	<div class="flex min-w-0 items-center gap-2 sm:flex-1" role="status">
		{#if dirty}
			<span class="badge badge-warning shrink-0">Unsaved changes</span>
		{:else}
			<span class="badge shrink-0">No changes</span>
		{/if}
	</div>
	<div class="ml-auto flex shrink-0 items-center gap-2 sm:order-3 sm:ml-0">
		{#if onReset}
			<button type="button" class="btn btn-sm" onclick={onReset} disabled={!dirty}>Reset</button>
		{/if}
		<button type="submit" class="btn btn-sm btn-primary" disabled={!dirty}>{submitLabel}</button>
	</div>
	<span class="save-bar-note order-last w-full sm:order-2 sm:w-auto sm:flex-1">{note}</span>
</div>
