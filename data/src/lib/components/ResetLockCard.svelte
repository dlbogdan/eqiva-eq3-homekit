<script lang="ts">
	import { eqivaForget, getEqivaStatus } from '$lib/services/eqiva';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { confirm } from '$lib/stores/confirm.svelte';

	/**
	 * Erase the stored EQIVA lock credential from the board.
	 *
	 * The board is asked what it holds *before* anything is destroyed, for two
	 * reasons: a confirmation naming the lock address and the user slot is the
	 * only evidence on screen that this is the right door, and with nothing
	 * registered there is nothing to confirm. One deliberate request, no polling.
	 *
	 * What the message has to say is the part that matters. The credential cannot
	 * be recovered from this device, and the lock is not told anything: it keeps
	 * the user slot it handed out until a user is removed in the vendor app, and
	 * a lock has few slots to give.
	 */
	let resettingLock = $state(false);

	const resetLock = async () => {
		if (resettingLock) return;
		resettingLock = true;
		try {
			let status;
			try {
				status = await getEqivaStatus();
			} catch (e) {
				notifications.addError(e instanceof Error ? e.message : 'Could not read the lock state');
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
			if (!ok) {
				return;
			}
			try {
				const result = await eqivaForget();
				if (result.registered === false) {
					notifications.addSuccess(
						`${which} forgotten. Register it again from its Key Card.`
					);
					window.dispatchEvent(new Event('eqiva:refresh'));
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

<div class="panel danger-panel panel-pad flex flex-col gap-3">
	<div>
		<h2 class="panel-title">Forget lock</h2>
		<p class="panel-sub">
			Erase the stored Bluetooth credential so the lock can be paired again from its Key
			Card. The lock keeps the user slot until a user is deleted in the vendor app.
		</p>
	</div>
	<div>
		<button type="button" class="btn btn-danger btn-sm" disabled={resettingLock} onclick={resetLock}>
			{#if resettingLock}
				<span class="loading-spinner loading-xs"></span>
			{/if}
			Forget lock
		</button>
	</div>
</div>
