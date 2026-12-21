<script lang="ts">
	let { error }: { error: string | null | undefined } = $props();
</script>

<div class="alert alert-error" role="alert">
	<span class="min-w-0 flex-1">Error: {error}</span>
	<button type="button" class="btn btn-sm shrink-0" onclick={() => location.reload()}>Retry</button>
</div>
