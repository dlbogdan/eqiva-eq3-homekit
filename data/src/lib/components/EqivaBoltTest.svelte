<script lang="ts">
	import { onMount } from 'svelte';
	import {
		eqivaAction,
		explainEqivaError,
		getEqivaStatus,
		type EqivaStatus
	} from '$lib/services/eqiva';
	import Icon from './Icon.svelte';

	let { compact = false }: { compact?: boolean } = $props();

	// Bench/door test surface: ask the board to lock or unlock and read back what the
	// lock itself reported. Deliberately separate from the pairing card - pairing is a
	// one-time setup, this is the thing you tap while standing at the door watching the
	// bolt. Everything shown comes from the board (`GET /eqiva/status`), nothing is
	// inferred here, because the point of the test is to see what the lock actually
	// answered rather than what the request asked for.

	let status = $state<EqivaStatus | null>(null);
	let busy = $state<'' | 'lock' | 'unlock' | 'read'>('');
	let note = $state('');
	let error = $state('');
	let waitToken = 0;

	function endWait(token: number) {
		if (token === waitToken) busy = '';
	}

	function stopWaiting() {
		waitToken++;
		busy = '';
		error = '';
		note = 'Stopped waiting for the lock. The request may still finish on the board.';
	}

	// Two vocabularies, kept apart exactly as the board keeps them apart.
	//
	//   HOME_STATES  where the bolt is, in the lock layer's terms - the same values
	//                HomeKit's LockCurrentState uses. Used for `verifiedState` and
	//                `requestedTarget`.
	//   WIRE_STATES  the status code the lock itself sent on the wire. Used for
	//                `lastJob.lockStatus`, the thing to read when deciding whether
	//                the lock answered.
	//
	// Decoding one with the other's names is not cosmetic: read with the wire table,
	// a real unlock (0) says "unknown" and a real lock (1) says "moving", which is
	// how a working lock once looked broken on this very page.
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

	// The board says "ok" when a session ended without fault; only a real fault name
	// is worth explaining.
	const fault = $derived(
		status?.lastJob?.error && status.lastJob.error !== 'ok' ? status.lastJob.error : ''
	);

	const verified = $derived(status ? homeName(status.verifiedState) : 'checking…');

	// Whether the lock can see its own bolt. The board knows this two ways: it watched
	// a position it had already reported go away (`position-lost`, which is what the
	// lock does when the cells come out), or it never had a position and several reads
	// in a row refused to name one (`unknown-reads`). Neither is a radio fault, and
	// only a bolt that has travelled both directions fixes it.
	const calibrationReasonNote = $derived(
		status?.calibrationReason === 'position-lost'
			? ' - it named one before and forgot, which is what this lock does when the cells come out'
			: status?.calibrationReason === 'unknown-reads'
				? ` - ${status?.calibrationUnknownReads ?? 0} reads in a row refused to name it`
				: ''
	);
	const verifiedAge = $derived(
		status?.verifiedAgeMs === undefined
			? ''
			: `${Math.round(status.verifiedAgeMs / 1000)} s ago`
	);
	const wanted = $derived(
		status?.requestedTarget === undefined || status.requestedTarget === status.verifiedState
			? ''
			: homeName(status.requestedTarget)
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

	async function refresh() {
		try {
			status = await getEqivaStatus();
			error = '';
		} catch (err) {
			error = explainEqivaError(err instanceof Error ? err.message : String(err));
		}
	}

	// A command is a Bluetooth session, not an HTTP result, and this lock is slow in
	// three ways that all matter to a person standing at the door: a session costs
	// 5-8 s, the bolt may not start moving for 5-15 s after the command, and the
	// lock says nothing while the motor runs. So an answer can be a minute away.
	//
	// Waiting on `verifiedState` alone was wrong twice over: it returned on the first
	// reading that happened to hold a resting position, which is the position from
	// *before* the command, so the card reported what the bolt had been doing rather
	// than what it did. Instead: wait for a session to have run (`jobsRun` moved),
	// and for that session to have left the bolt at rest.
	async function awaitVerdict(prevJobs: number, want: number, token: number, seconds = 90) {
		const deadline = Date.now() + seconds * 1000;
		while (Date.now() < deadline && token === waitToken) {
			await new Promise((resolve) => setTimeout(resolve, 2000));
			await refresh();
			const job = status?.lastJob;
			if ((status?.counters.jobsRun ?? 0) <= prevJobs || !job) continue;
			if (status?.inMotion) continue; // bolt still travelling; the board is reading again
			if (want >= 0 && (status?.verifiedState ?? -1) === want) return;
			if (fault || job.commandSent === false) return;
			if (want < 0) return; // a plain read: any new answer at rest is the answer
		}
	}

	/**
	 * The arithmetic of "exactly one motion" and "no motion at all", from the board's own
	 * counters rather than from ears at the door: `commandsSent` moves only when a
	 * COMMAND reached the bolt, `writesSkipped` only when a read inside that same session
	 * proved the bolt was already where the ask would put it.
	 */
	function receiptLine(receipt: { seq: number; sendsBefore: number }) {
		const sends = status?.counters.commandsSent;
		const skips = status?.counters.writesSkipped;
		const delta =
			typeof sends === 'number' && receipt.sendsBefore >= 0 ? sends - receipt.sendsBefore : undefined;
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
			`request #${receipt.seq} ${status?.lastRequestVerdict ?? 'no verdict'}` +
			`${asked ? `, ${asked}` : ''}${skipped} (sends ${sends ?? '-'} / skips ${skips ?? '-'})`
		);
	}

	// An accepted actuation answers with a request id owned by this boot. Waiting on that
	// id, rather than on the job counters, is what keeps a verdict on this card about the
	// tap that produced it: a poll, or somebody else's ask, moves the counters just the
	// same. A boot id that moves mid-request means the answer is lost, not late.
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

	/** What the last session actually did, in the order the facts arrive. */
	function verdict(which: 'lock' | 'unlock', receipt?: { seq: number; sendsBefore: number }) {
		const job = status?.lastJob;
		if (!job) return `${which}: the board has not run a session yet`;
		const said = `lock said ${wireName(job.lockStatus)}`;
		const want = which === 'lock' ? 1 : 0;
		const facts = receipt ? ` | ${receiptLine(receipt)}` : '';
		if ((status?.verifiedState ?? -1) === want) {
			return `${which}: bolt is ${verified}${job.commandSent ? '' : ', and no command was needed'}${facts}`;
		}
		if (status?.inMotion)
			return `${which}: bolt still moving (${said}); the board is reading again${facts}`;
		if (!job.commandSent) {
			return `${which}: nothing was sent - ${said}${job.writeSkipped ? ', because a fresh read in that session found the bolt already there' : ''}${facts}`;
		}
		if (!job.motionSeen) {
			return `${which}: the lock never reported the bolt moving - ${said}${fault ? ` (${explainEqivaError(fault)})` : ''}${facts}`;
		}
		return `${which}: the bolt moved and ended ${verified} - ${said}${fault ? ` (${explainEqivaError(fault)})` : ''}${facts}`;
	}

	async function act(which: 'lock' | 'unlock') {
		const token = ++waitToken;
		busy = which;
		note = `Sending ${which}…`;
		error = '';
		const prevJobs = status?.counters.jobsRun ?? 0;
		const sendsBefore = status?.counters.commandsSent ?? -1;
		try {
			const ack = await eqivaAction(which);
			if (token !== waitToken) return;
			if (!ack.queued) {
				note = ack.message ?? `${which} was refused before it reached the worker`;
				return;
			}
			if (ack.requestSeq) {
				note = `${which} accepted as request #${ack.requestSeq}: the session runs on the board, then the bolt may take 5-15 s to start`;
				const how = await awaitRequest(ack.requestSeq, ack.bootId ?? status?.bootId, token);
				if (token !== waitToken) return;
				if (how === 'rebooted') {
					note = `request #${ack.requestSeq}: the board restarted, so this boot has no answer for it`;
				} else {
					note =
						verdict(which, { seq: ack.requestSeq, sendsBefore }) +
						(how === 'timeout' ? ' | no verdict within 120 s, and an unfinished request is not a pass' : '');
				}
			} else {
				note = `${which} queued (no request id from this board): the session runs on the board, then the bolt may take 5-15 s to start`;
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
			note = `Lock reports ${verified}${lastJob ? ` (wire: ${wireName(lastJob.lockStatus)})` : ''}`;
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
			if (!busy) void refresh();
		}, 5000);
		const onExternalRefresh = () => {
			if (!busy) void refresh();
		};
		window.addEventListener('eqiva:refresh', onExternalRefresh);
		return () => {
			clearInterval(timer);
			window.removeEventListener('eqiva:refresh', onExternalRefresh);
		};
	});
</script>

<div class="panel panel-pad flex flex-col gap-4">
	<div class="flex items-start justify-between gap-3">
		<div>
			<h2 class="panel-title">{compact ? 'Lock status' : 'Bolt control'}</h2>
			<p class="panel-sub">Lock and unlock the door and read back what the lock reports.</p>
		</div>
		{#if status?.linkUp}
			<span class="badge badge-success">Link up</span>
		{:else if status}
			<span class="badge">Link down</span>
		{:else}
			<span class="badge badge-outline" role="status">Checking link…</span>
		{/if}
	</div>

	<div class="flex flex-wrap items-baseline gap-x-3 gap-y-1">
		<span class="text-3xl font-bold tracking-tight" role="status" aria-live="polite">{verified}</span>
		{#if status?.inMotion}
			<span class="badge badge-info">bolt moving</span>
		{/if}
		{#if wanted}
			<span class="badge badge-outline">wanted: {wanted}</span>
		{/if}
		{#if verifiedAge}
			<span class="text-xs text-muted">verified {verifiedAge}</span>
		{/if}
		{#if status?.calibrationNeeded}
			<span class="badge badge-warning" role="alert">calibration needed</span>
		{/if}
	</div>

	{#if status?.calibrationNeeded}
		<p class="alert alert-warning" role="alert">
			The lock cannot tell where its bolt is{calibrationReasonNote}. It will answer
			&laquo;unknown&raquo; to every read, and a Lock or Unlock now cannot be confirmed
			either way. It learns again only once the bolt has travelled <strong>both</strong>
			directions: run one Lock, let it finish however it ends, then one Unlock, and do not
			press again while a request is still open.
		</p>
	{/if}

	<div class="flex flex-wrap gap-2">
		<button class="btn {status?.verifiedState === 1 ? 'btn-outline' : 'btn-primary'}" type="button" disabled={busy !== '' || !canActuate}
			onclick={() => act('lock')}>
			{#if busy === 'lock'}
				<span class="loading-spinner loading-xs"></span>
			{/if}
			Lock
		</button>
		<button class="btn {status?.verifiedState === 1 ? 'btn-primary' : 'btn-outline'}" type="button" disabled={busy !== '' || !canActuate}
			onclick={() => act('unlock')}>
			{#if busy === 'unlock'}
				<span class="loading-spinner loading-xs"></span>
			{/if}
			Unlock
		</button>
		<button class="btn btn-outline" type="button" disabled={busy !== ''} onclick={() => readState()}>
			{#if busy === 'read'}
				<span class="loading-spinner loading-xs"></span>
			{:else}
				<Icon name="refresh" size={15} />
			{/if}
			Read state
		</button>
	</div>

	{#if busy}
		<p class="flex flex-wrap items-center gap-2 text-xs text-muted" role="status">
			Waiting for the lock…
			<button type="button" class="link" onclick={stopWaiting}>Stop waiting</button>
		</p>
	{/if}
	{#if note}
		<p class="text-[12.5px] leading-relaxed" role="status">{note}</p>
	{/if}
	{#if error}
		<p class="alert alert-error" role="alert">{error}</p>
	{/if}
	{#if blockedBecause}
		<p class="text-xs text-muted">Lock/Unlock are disabled: {blockedBecause}.</p>
	{/if}

	{#if !compact}
		<details class="subpanel">
			<summary class="text-xs font-semibold text-muted">Diagnostics</summary>
			<div class="mt-3 space-y-2">
				<p class="text-xs leading-relaxed text-muted">
					{#if status}
						registered {status.registered ? 'yes' : 'no'} · credential
						{status.credentialConfirmed ? 'confirmed' : status.pendingPairing ? 'pending' : 'none'}
						{#if status.address}· lock {status.address}{/if}
						{#if status.userId !== undefined}· user {status.userId}{/if}
						· jobs {status.counters.jobsRun} run / {status.counters.jobsFailed} failed
						{#if status.counters.jobsDropped}/ {status.counters.jobsDropped} dropped{/if}
						{#if status.counters.commandsSent !== undefined}
							· since boot: {status.counters.commandsSent} COMMAND {status.counters.commandsSent === 1 ? 'write' : 'writes'}
							/ {status.counters.writesSkipped ?? 0} skipped by a fresh read
						{/if}
						{#if status.requestSeq}
							· request #{status.requestSeq} outstanding{#if status.lastFinishedRequest}
								, last was #{status.lastFinishedRequest}: {status.lastRequestVerdict ?? 'unknown'}{/if}
						{:else if status.lastFinishedRequest}
							· last request #{status.lastFinishedRequest}: {status.lastRequestVerdict ?? 'unknown'}
						{/if}
					{:else}
						Reading the board…
					{/if}
				</p>

				{#if lastJob?.stage}
					<p class="text-xs leading-relaxed text-muted">
						last session: {lastJob.stage}
						· lock said {wireName(lastJob.lockStatus)}
						· {lastJob.commandSent ? 'command sent' : lastJob.writeSkipped ? 'write skipped: the bolt was already there' : 'read only'}
						· {lastJob.motionSeen ? 'motion seen' : 'no motion'}
						{#if fault}· {explainEqivaError(fault)}{/if}
						{#if lastJob.bleRssi !== undefined}· BLE {lastJob.bleRssi} dBm{/if}
					</p>
				{/if}

				{#if status?.followUpInMs}
					<p class="text-xs leading-relaxed text-muted">
						the board will {status.followUpDecides === false ? 'read the lock again' : 'read and decide again for the request it never wrote'} in {Math.ceil(status.followUpInMs / 1000)} s
					</p>
				{/if}
			</div>
		</details>
	{/if}
</div>
