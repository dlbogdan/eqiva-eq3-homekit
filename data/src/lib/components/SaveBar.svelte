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
	<div class="flex items-center gap-2 min-w-0">
		{#if dirty}
			<span class="badge badge-warning">Unsaved changes</span>
		{:else}
			<span class="badge">No changes</span>
		{/if}
		<span class="save-bar-note">{note}</span>
	</div>
	<div class="flex items-center gap-2">
		{#if onReset}
			<button type="button" class="btn btn-sm" onclick={onReset} disabled={!dirty}>Reset</button>
		{/if}
		<button type="submit" class="btn btn-sm btn-primary" disabled={!dirty}>{submitLabel}</button>
	</div>
</div>
