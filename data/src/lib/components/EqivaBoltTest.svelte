<script lang="ts">
	import { onMount } from 'svelte';
	import { eqivaAction, explainEqivaError } from '$lib/services/eqiva';
	import { eqivaStatusState, refreshEqivaStatus } from '$lib/stores/eqivaStatus.svelte';
	import { presentLock } from '$lib/utils/lockState';
	import Icon from './Icon.svelte';
	import LockArt from './LockArt.svelte';
	import UiIcon from './UiIcon.svelte';

	let { compact = false }: { compact?: boolean } = $props();

	// Bench/door test surface: ask the board to lock or unlock and read back what the
	// lock itself reported. Everything shown comes from GET /eqiva/status; nothing is
	// inferred from an HTTP acknowledgement. The snapshot is shared by every lock
	// component so opening the page makes one request, not three competing ones.
	const status = $derived(eqivaStatusState.status);
	const statusError = $derived(eqivaStatusState.error);
	let busy = $state<'' | 'lock' | 'unlock' | 'read'>('');
	let note = $state('');
	let error = $state('');
	let receipt = $state<{ seq: number; sendsBefore: number } | null>(null);
	let waitToken = 0;

	function endWait(token: number) {
		if (token === waitToken) busy = '';
	}

	function stopWaiting() {
		waitToken++;
		busy = '';
		error = '';
		note = 'Stopped waiting. The request may still finish on the board.';
	}

	// Two vocabularies, kept apart exactly as the board keeps them apart.
	// HOME_STATES is the lock layer (HomeKit LockCurrentState); WIRE_STATES is what
	// the lock itself sent. Decoding one with the other made a real unlock look unknown.
	const HOME_STATES: Record<number, string> = {
		[-1]: 'never verified',
		0: 'unlocked',
		1: 'locked',
		2: 'jammed',
		3: 'unknown'
	};
	const WIRE_STATES: Record<number, string> = {
		[-1]: 'no reading',
		0: 'unknown',
		1: 'moving',
		2: 'unlocked',
		3: 'locked',
		4: 'opened'
	};
	const homeName = (code?: number) => HOME_STATES[code ?? -1] ?? `code ${code}`;
	const wireName = (code?: number) => WIRE_STATES[code ?? -1] ?? `code ${code}`;

	const fault = $derived(
		status?.lastJob?.error && status.lastJob.error !== 'ok' ? status.lastJob.error : ''
	);
	const verified = $derived(status ? homeName(status.verifiedState) : 'checking…');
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
	const lastJob = $derived(status?.lastJob);
	const canActuate = $derived(Boolean(status?.registered && status?.credentialConfirmed));
	const blockedBecause = $derived(
		!status
			? 'the board has not answered yet'
			: !status.registered
				? 'no lock registered'
				: !status.credentialConfirmed
					? 'the credential is still pending confirmation'
					: ''
	);

	async function refresh(force = false) {
		await refreshEqivaStatus({ force });
	}

	// A command is a slow Bluetooth session: accepted, queued, then the bolt may start
	// moving many seconds later. Wait for the request we asked for, and for movement to
	// stop, rather than treating any resting reading as the new position.
	async function awaitVerdict(prevJobs: number, want: number, token: number, seconds = 90) {
		const deadline = Date.now() + seconds * 1000;
		while (Date.now() < deadline && token === waitToken) {
			await new Promise((resolve) => setTimeout(resolve, 2000));
			await refresh();
			const job = status?.lastJob;
			if ((status?.counters.jobsRun ?? 0) <= prevJobs || !job) continue;
			if (status?.inMotion) continue;
			if (want >= 0 && (status?.verifiedState ?? -1) === want) return;
			if (fault || job.commandSent === false) return;
			if (want < 0) return;
		}
	}

	/** Low-level receipt for Diagnostics, not for the primary status line. */
	function receiptLine(next: { seq: number; sendsBefore: number }) {
		const sends = status?.counters.commandsSent;
		const skips = status?.counters.writesSkipped;
		const delta =
			typeof sends === 'number' && next.sendsBefore >= 0 ? sends - next.sendsBefore : undefined;
		const asked =
			delta === undefined
				? ''
				: delta === 0
					? 'no COMMAND sent'
					: `${delta} COMMAND${delta === 1 ? '' : 's'} sent`;
		const skipped = status?.lastJob?.writeSkipped
			? ', a fresh read said the bolt was already there'
			: '';
		return (
			`request #${next.seq} ${status?.lastRequestVerdict ?? 'no verdict'}` +
			`${asked ? `, ${asked}` : ''}${skipped} (sends ${sends ?? '-'} / skips ${skips ?? '-'})`
		);
	}

	// Wait on the request id owned by this boot, not just the counters: another poll or
	// tab can move the counters. A changed boot id means this answer was lost on reboot.
	async function awaitRequest(seq: number, boot: number | undefined, token: number, seconds = 120) {
		const deadline = Date.now() + seconds * 1000;
		while (Date.now() < deadline && token === waitToken) {
			await new Promise((resolve) => setTimeout(resolve, 2000));
			await refresh();
			if (boot !== undefined && status?.bootId !== undefined && status.bootId !== boot)
				return 'rebooted';
			if ((status?.lastFinishedRequest ?? 0) === seq) return 'finished';
		}
		return 'timeout';
	}

	/** What the last session did, in the order the facts arrived. */
	function verdict(which: 'lock' | 'unlock') {
		const job = status?.lastJob;
		if (!job) return `${which}: the board has not run a session yet.`;
		const said = `lock said ${wireName(job.lockStatus)}`;
		const want = which === 'lock' ? 1 : 0;
		if ((status?.verifiedState ?? -1) === want) {
			return `Bolt is ${verified}${job.commandSent ? '' : '; no command was needed'}.`;
		}
		if (status?.inMotion) return `${which}: bolt still moving; reading again.`;
		if (!job.commandSent) {
			return `Nothing was sent — ${said}${job.writeSkipped ? '; the bolt was already there' : ''}.`;
		}
		if (!job.motionSeen) {
			return `The lock never reported movement — ${said}${fault ? `. ${explainEqivaError(fault)}` : ''}`;
		}
		return `Bolt moved and ended ${verified} — ${said}${fault ? `. ${explainEqivaError(fault)}` : ''}.`;
	}

	async function act(which: 'lock' | 'unlock') {
		const token = ++waitToken;
		busy = which;
		note = `Sending ${which}…`;
		error = '';
		receipt = null;
		const prevJobs = status?.counters.jobsRun ?? 0;
		const sendsBefore = status?.counters.commandsSent ?? -1;
		try {
			const ack = await eqivaAction(which);
			if (token !== waitToken) return;
			if (!ack.queued) {
				note = ack.message ?? `${which} was refused before it reached the worker.`;
				return;
			}
			if (ack.requestSeq) {
				receipt = { seq: ack.requestSeq, sendsBefore };
				note = `Request #${ack.requestSeq} sent. The lock may take 5–15 s to start.`;
				const how = await awaitRequest(ack.requestSeq, ack.bootId ?? status?.bootId, token);
				if (token !== waitToken) return;
				if (how === 'rebooted') {
					note = `Request #${ack.requestSeq} lost after the board restarted.`;
				} else {
					note = verdict(which) + (how === 'timeout' ? ' No verdict within 120 s.' : '');
				}
			} else {
				note = `${which} queued. Waiting for the lock…`;
				await awaitVerdict(prevJobs, which === 'lock' ? 1 : 0, token);
				if (token !== waitToken) return;
				note = verdict(which);
			}
		} catch (err) {
			if (token !== waitToken) return;
			error = explainEqivaError(err instanceof Error ? err.message : String(err));
			note = '';
		} finally {
			endWait(token);
		}
	}

	async function readState() {
		const token = ++waitToken;
		busy = 'read';
		error = '';
		note = 'Asking the lock where the bolt is…';
		const prevJobs = status?.counters.jobsRun ?? 0;
		try {
			await eqivaAction('status');
			await awaitVerdict(prevJobs, -1, token, 30);
			if (token !== waitToken) return;
			note = `Lock reports ${verified}${lastJob ? ` (wire: ${wireName(lastJob.lockStatus)})` : ''}.`;
		} catch (err) {
			if (token !== waitToken) return;
			error = explainEqivaError(err instanceof Error ? err.message : String(err));
			note = '';
		} finally {
			endWait(token);
		}
	}

	onMount(() => {
		void refresh();
		const timer = setInterval(() => {
			// Only poll a registered lock, and never stack requests while one is open.
			if (busy || document.hidden || !eqivaStatusState.status?.registered) return;
			void refresh();
		}, 5000);
		const onVisibility = () => {
			if (!document.hidden && !busy && eqivaStatusState.status?.registered) void refresh();
		};
		document.addEventListener('visibilitychange', onVisibility);
		return () => {
			clearInterval(timer);
			document.removeEventListener('visibilitychange', onVisibility);
		};
	});
</script>

<section class="panel p-4 sm:p-5" aria-label="Lock control">
	<div class="flex items-center gap-4 sm:gap-5">
		<div class="shrink-0 {toneClass}">
			<LockArt state={view.art} size={compact ? 76 : 88} />
		</div>
		<div class="min-w-0 flex-1">
			<h2 class="m-0 text-[30px] font-bold leading-none tracking-[-0.045em] sm:text-[34px]" role="status" aria-live="polite">{view.label}</h2>
			<p class="mt-1 flex flex-wrap items-center gap-x-2 gap-y-1 text-xs text-muted">
				{#if !status}
					{statusError ? 'No status from the board' : 'Reading lock status…'}
				{:else if view.pending}
					<span class="inline-flex items-center gap-1 text-base-content">
						<UiIcon name="clock" size={13} />
						{#if status.inMotion}Moving{view.target ? ` to ${view.target.toLowerCase()}` : ''}{:else}Waiting for lock{view.target ? ` → ${view.target.toLowerCase()}` : ''}{/if}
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

	<div class="mt-4 flex flex-wrap gap-2">
		<button
			class="btn btn-lg {status?.verifiedState === 1 ? 'btn-outline' : 'btn-primary'}"
			type="button"
			disabled={busy !== '' || !canActuate}
			onclick={() => act('lock')}
		>
			{#if busy === 'lock'}
				<span class="loading-spinner loading-sm"></span>
			{:else}
				<Icon name="lock" size={18} />
			{/if}
			Lock
		</button>
		<button
			class="btn btn-lg {status?.verifiedState === 1 ? 'btn-primary' : 'btn-outline'}"
			type="button"
			disabled={busy !== '' || !canActuate}
			onclick={() => act('unlock')}
		>
			{#if busy === 'unlock'}
				<span class="loading-spinner loading-sm"></span>
			{:else}
				<UiIcon name="unlock" size={18} />
			{/if}
			Unlock
		</button>
		<button
			class="btn btn-lg btn-ghost"
			type="button"
			disabled={busy !== '' || !status?.registered}
			onclick={() => readState()}
		>
			{#if busy === 'read'}
				<span class="loading-spinner loading-sm"></span>
			{:else}
				<Icon name="refresh" size={18} />
			{/if}
			Refresh
		</button>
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

	{#if busy}
		<p class="mt-3 flex flex-wrap items-center gap-2 text-xs text-muted" role="status">
			Waiting for the lock…
			<button type="button" class="link" onclick={stopWaiting}>Stop waiting</button>
		</p>
	{/if}
	{#if note}
		<p class="mt-3 text-[12.5px] leading-relaxed" role="status">{note}</p>
	{/if}
	{#if error || statusError}
		<div class="alert alert-error mt-3 items-center" role="alert">
			<span class="min-w-0 flex-1">{error || statusError}</span>
			{#if statusError && !status}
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
	{#if blockedBecause}
		<p class="mt-3 text-xs text-muted">Lock and Unlock are unavailable: {blockedBecause}.</p>
	{/if}

	{#if !compact}
		<details class="disclosure mt-3">
			<summary>Diagnostics</summary>
			<div class="disclosure-body space-y-2 text-xs leading-relaxed text-muted">
				<p>
					{#if status}
						registered {status.registered ? 'yes' : 'no'} · credential
						{status.credentialConfirmed ? 'confirmed' : status.pendingPairing ? 'pending' : 'none'}
						{#if status.address}· lock {status.address}{/if}
						{#if status.userId !== undefined}· user {status.userId}{/if}
						· jobs {status.counters.jobsRun} run / {status.counters.jobsFailed} failed
						{#if status.counters.jobsDropped}/ {status.counters.jobsDropped} dropped{/if}
						{#if status.counters.commandsSent !== undefined}
							· since boot: {status.counters.commandsSent} COMMAND {status.counters.commandsSent === 1
								? 'write'
								: 'writes'}
							/ {status.counters.writesSkipped ?? 0} skipped by a fresh read
						{/if}
						{#if status.requestSeq}
							· request #{status.requestSeq} outstanding{#if status.lastFinishedRequest}
								, last was #{status.lastFinishedRequest}: {status.lastRequestVerdict ?? 'unknown'}{/if}
						{:else if status.lastFinishedRequest}
							· last request #{status.lastFinishedRequest}: {status.lastRequestVerdict ?? 'unknown'}
						{/if}
						· Bluetooth {status.linkUp ? 'linked' : 'idle'}
					{:else}
						Reading the board…
					{/if}
				</p>

				{#if receipt}
					<p>{receiptLine(receipt)}</p>
				{/if}
				{#if lastJob?.stage}
					<p>
						last session: {lastJob.stage}
						· lock said {wireName(lastJob.lockStatus)}
						· {lastJob.commandSent
							? 'command sent'
							: lastJob.writeSkipped
								? 'write skipped: the bolt was already there'
								: 'read only'}
						· {lastJob.motionSeen ? 'motion seen' : 'no motion'}
						{#if fault}· {explainEqivaError(fault)}{/if}
						{#if lastJob.bleRssi !== undefined}· BLE {lastJob.bleRssi} dBm{/if}
					</p>
				{/if}
				{#if status?.followUpInMs}
					<p>
						the board will {status.followUpDecides === false
							? 'read the lock again'
							: 'read and decide again for the request it never wrote'} in {Math.ceil(
							status.followUpInMs / 1000
						)} s
					</p>
				{/if}
			</div>
		</details>
	{/if}
</section>
