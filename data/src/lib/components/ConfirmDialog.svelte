<script lang="ts">
	import { onDestroy } from 'svelte';
	import { confirmUi, settleConfirm } from '$lib/stores/confirm.svelte';

	let dialogEl = $state<HTMLDialogElement | null>(null);
	let cancelEl = $state<HTMLButtonElement | null>(null);
	let shownId = 0;

	$effect(() => {
		const request = confirmUi.request;
		if (!request || !dialogEl || shownId === request.id) return;
		shownId = request.id;
		if (!dialogEl.open) dialogEl.showModal();
		cancelEl?.focus();
	});

	function cancel() {
		dialogEl?.close();
		settleConfirm(false);
	}

	function accept() {
		dialogEl?.close();
		settleConfirm(true);
	}

	onDestroy(() => {
		if (confirmUi.request) settleConfirm(false);
	});
</script>

{#if confirmUi.request}
	{@const request = confirmUi.request}
	<dialog
		bind:this={dialogEl}
		role="alertdialog"
		aria-labelledby="confirm-dialog-title"
		aria-describedby="confirm-dialog-message"
		class="confirm-dialog"
		oncancel={(event) => {
			event.preventDefault();
			cancel();
		}}
		onclick={(event) => {
			if (event.target === dialogEl) cancel();
		}}
	>
		<h2 id="confirm-dialog-title" class="panel-title text-base">{request.title}</h2>
		<p id="confirm-dialog-message" class="confirm-message">{request.message}</p>
		<div class="mt-4 flex justify-end gap-2">
			<button type="button" class="btn btn-sm" bind:this={cancelEl} onclick={cancel}>
				{request.cancelLabel ?? 'Cancel'}
			</button>
			<button
				type="button"
				class="btn btn-sm {request.danger ? 'btn-danger' : 'btn-primary'}"
				onclick={accept}
			>
				{request.confirmLabel ?? 'Confirm'}
			</button>
		</div>
	</dialog>
{/if}
