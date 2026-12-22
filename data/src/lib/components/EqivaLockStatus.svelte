<script lang="ts">
	import { onMount } from 'svelte';
	import { eqivaStatusState, refreshEqivaStatus } from '$lib/stores/eqivaStatus.svelte';
	import { presentLock } from '$lib/utils/lockState';
	import LockArt from './LockArt.svelte';
	import UiIcon from './UiIcon.svelte';

	const status = $derived(eqivaStatusState.status);
	const statusError = $derived(eqivaStatusState.error);
	const verified = $derived(status ? presentLock(status).label : 'Checking…');
	const view = $derived.by(() => {
		if (status) return presentLock(status);
		if (statusError) {
			return { art: 'unknown' as const, label: 'Board unavailable', tone: 'error' as const, pending: false, target: '' };
		}
		return presentLock(null);
	});
	const toneClass = $derived(
		view.tone === 'accent'
			? 'text-primary'
			: view.tone === 'warn'
				? 'text-warn'
				: view.tone === 'error'
					? 'text-bad'
					: 'text-muted'
	);
	const calibrationReasonNote = $derived(
		status?.calibrationReason === 'position-lost'
			? '- it named one before and forgot, which is what this lock does when the cells come out'
			: status?.calibrationReason === 'unknown-reads'
				? `- ${status?.calibrationUnknownReads ?? 0} reads in a row refused to name it`
				: ''
	);
	const verifiedAge = $derived(
		status?.verifiedAgeMs === undefined ? '' : `${Math.round(status.verifiedAgeMs / 1000)} s ago`
	);

	async function refresh(force = false) {
		await refreshEqivaStatus({ force });
	}

	onMount(() => {
		void refresh();
		const timer = setInterval(() => {
			if (document.hidden || !eqivaStatusState.status?.registered) return;
			void refresh();
		}, 5000);
		const onVisibility = () => {
			if (!document.hidden && eqivaStatusState.status?.registered) void refresh();
		};
		document.addEventListener('visibilitychange', onVisibility);
		return () => {
			clearInterval(timer);
			document.removeEventListener('visibilitychange', onVisibility);
		};
	});
</script>

<section class="panel p-4 sm:p-5" aria-label="Lock status">
	<div class="flex items-center gap-4 sm:gap-5">
		<div class="shrink-0 {toneClass}">
			<LockArt state={view.art} size={88} />
		</div>
		<div class="min-w-0 flex-1">
			<h2
				class="m-0 text-[30px] font-bold leading-none tracking-[-0.045em] sm:text-[34px]"
				role="status"
				aria-live="polite"
			>
				{view.label}
			</h2>
			<p class="mt-1 flex flex-wrap items-center gap-x-2 gap-y-1 text-xs text-muted">
				{#if !status}
					{statusError ? 'No status from the board' : 'Reading lock status…'}
				{:else if view.pending}
					<span class="inline-flex items-center gap-1 text-base-content">
						<UiIcon name="clock" size={13} />
						{#if status.inMotion}
							Moving{view.target ? ` to ${view.target.toLowerCase()}` : ''}
						{:else}
							Waiting for lock{view.target ? ` → ${view.target.toLowerCase()}` : ''}
						{/if}
					</span>
					{#if verifiedAge}<span>Last verified {verified}</span>{/if}
				{:else if verifiedAge && status.registered && !status.calibrationNeeded && !status.credentialSuspect}
					Verified {verifiedAge}
				{:else if status.registered}
					Reported by the lock
				{/if}
			</p>
		</div>
	</div>

	{#if status?.calibrationNeeded}
		<div class="alert alert-warning mt-4 flex-col gap-1" role="alert">
			<p>
				The lock cannot tell where its bolt is. It must travel in <strong>both directions</strong>:
				run one Lock, wait for it to finish, then one Unlock. Do not press again while a request is
				still open.
			</p>
			{#if calibrationReasonNote}
				<p class="text-[11.5px] text-muted">Reason {calibrationReasonNote}</p>
			{/if}
		</div>
	{/if}

	{#if statusError}
		<div class="alert alert-error mt-3 items-center" role="alert">
			<span class="min-w-0 flex-1">{statusError}</span>
			{#if !status}
				<button
					type="button"
					class="btn btn-sm shrink-0"
					disabled={eqivaStatusState.loading}
					onclick={() => refresh(true)}
				>
					Retry
				</button>
			{/if}
		</div>
	{/if}
</section>
