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

{#if dirty}
	<div class="save-bar" role="status">
		<div class="flex w-full items-center justify-between gap-3">
			<span class="badge badge-warning shrink-0">Unsaved changes</span>
			<div class="ml-auto flex shrink-0 items-center gap-2">
				{#if onReset}
					<button type="button" class="btn btn-sm btn-ghost" onclick={onReset}>Discard</button>
				{/if}
				<button type="submit" class="btn btn-primary">{submitLabel}</button>
			</div>
		</div>
		<span class="save-bar-note">{note}</span>
	</div>
{/if}
