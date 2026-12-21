<script lang="ts">
	import { eqivaForget } from '$lib/services/eqiva';
	import { eqivaStatusState, refreshEqivaStatus } from '$lib/stores/eqivaStatus.svelte';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { confirm } from '$lib/stores/confirm.svelte';

	// Ask the board what it holds before destroying anything: the confirmation names the
	// lock address and user slot. The lock keeps that slot until removed in the vendor app.
	let resettingLock = $state(false);

	const resetLock = async () => {
		if (resettingLock) return;
		resettingLock = true;
		try {
			const status = await refreshEqivaStatus({ force: true });
			if (!status) {
				notifications.addError(eqivaStatusState.error || 'Could not read the lock state');
				return;
			}
			if (!status.registered && !status.pendingPairing) {
				notifications.addError(
					'No lock is registered on this board, so there is nothing to forget.'
				);
				return;
			}
			const which = status.address
				? `${status.address}${status.userId !== undefined ? `, user ${status.userId}` : ''}`
				: 'the registered lock';
			const warning =
				status.pendingPairing && !status.credentialConfirmed
					? '\n\nA pairing is in progress: part of it may already be stored in the lock.'
					: '';
			const ok = await confirm({
				title: `Forget ${which}?`,
				message:
					`Erasing ${which} from this board cannot be undone here: register again from its Key Card.\n\n` +
					`The lock keeps the user slot until removed in the vendor app. Nothing is sent over Bluetooth and the bolt does not move.` +
					warning,
				confirmLabel: 'Forget lock',
				danger: true
			});
			if (!ok) return;
			try {
				const result = await eqivaForget();
				if (result.registered === false) {
					notifications.addSuccess(
						`${which} forgotten. Register it again from its Key Card.`
					);
					await refreshEqivaStatus({ force: true });
				} else {
					notifications.addError(
						'The board erased nothing: it still reports a stored credential.'
					);
				}
			} catch (e) {
				notifications.addError(
					e instanceof Error ? e.message : 'The board refused the forget request'
				);
			}
		} finally {
			resettingLock = false;
		}
	};
</script>

<div class="flex items-center justify-between gap-3">
	<div class="min-w-0">
		<h3 class="text-sm font-semibold">Forget lock</h3>
		<p class="text-xs text-muted">Erase this board&rsquo;s stored credential.</p>
	</div>
	<button
		type="button"
		class="btn btn-sm btn-danger shrink-0"
		disabled={resettingLock}
		onclick={resetLock}
	>
		{#if resettingLock}<span class="loading-spinner loading-xs"></span>{/if}
		Forget lock
	</button>
</div>
