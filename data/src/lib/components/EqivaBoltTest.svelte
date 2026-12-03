<script lang="ts">
	import { onMount } from 'svelte';
	import {
		eqivaAction,
		explainEqivaError,
		getEqivaStatus,
		type EqivaStatus,
	} from '$lib/services/eqiva';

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

	// The lock's own status codes, as reported by the board. `never verified` (-1) is a
	// real answer: it means no authenticated reading has come back yet, which is the
	// state to notice when a command appears to do nothing.
	const LOCK_STATES: Record<number, string> = {
		[-1]: 'never verified',
		0: 'unknown',
		1: 'moving',
		2: 'unlocked',
		3: 'locked',
		4: 'opened',
	};
	const stateName = (code?: number) => LOCK_STATES[code ?? -1] ?? `code ${code}`;

	const verified = $derived(stateName(status?.verifiedState));
	const verifiedAge = $derived(
		status?.verifiedAgeMs === undefined ? '' : `${Math.round(status.verifiedAgeMs / 1000)} s ago`,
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
					: '',
	);

	async function refresh() {
		try {
			status = await getEqivaStatus();
			error = '';
		} catch (err) {
			error = explainEqivaError(err instanceof Error ? err.message : String(err));
		}
	}

	// A command is a Bluetooth session, not an HTTP result: the answer is what the lock
	// reported afterwards, so the page keeps reading the board until the report moves.
	async function after(tries = 8) {
		for (let round = 0; round < tries; round += 1) {
			await new Promise((resolve) => setTimeout(resolve, 2000));
			await refresh();
			const state = status?.verifiedState ?? -1;
			if (state === 2 || state === 3 || state === 4) return;
		}
	}

	async function act(which: 'lock' | 'unlock') {
		busy = which;
		note = `Sending ${which}…`;
		error = '';
		try {
			const ack = await eqivaAction(which);
			note = ack.queued ? `${which} queued, waiting for the lock to answer…` : (ack.message ?? 'not queued');
			await after();
			note = status?.lastJob?.error
				? `${which}: the lock answered ${stateName(status.lastJob.lockStatus)} - ${explainEqivaError(status.lastJob.error)}`
				: `${which}: lock reports ${stateName(status?.verifiedState)}`;
		} catch (err) {
			error = explainEqivaError(err instanceof Error ? err.message : String(err));
			note = '';
		} finally {
			busy = '';
		}
	}

	async function readState() {
		busy = 'read';
		error = '';
		note = 'Asking the lock where the bolt is…';
		try {
			await eqivaAction('status');
			await after(6);
			note = `Lock reports ${stateName(status?.verifiedState)}`;
		} catch (err) {
			error = explainEqivaError(err instanceof Error ? err.message : String(err));
			note = '';
		} finally {
			busy = '';
		}
	}

	onMount(() => {
		void refresh();
		const timer = setInterval(() => {
			if (!busy) void refresh();
		}, 5000);
		return () => clearInterval(timer);
	});
</script>

<div class="card bg-base-200 shadow-xl border border-base-300">
	<div class="card-body gap-4">
		<h2 class="card-title">Bolt test</h2>

		<div class="flex flex-wrap items-baseline gap-x-3 gap-y-1">
			<span class="text-2xl font-semibold" role="status" aria-live="polite">{verified}</span>
			{#if verifiedAge}
				<span class="text-sm text-base-content/60">verified {verifiedAge}</span>
			{/if}
			{#if status?.linkUp}
				<span class="badge badge-outline badge-sm">link up</span>
			{:else}
				<span class="badge badge-outline badge-sm">link down</span>
			{/if}
		</div>

		<p class="text-sm text-base-content/70">
			{#if status}
				registered {status.registered ? 'yes' : 'no'} · credential
				{status.credentialConfirmed ? 'confirmed' : status.pendingPairing ? 'pending' : 'none'}
				{#if status.address}· lock {status.address}{/if}
				{#if status.userId !== undefined}· user {status.userId}{/if}
				· jobs {status.counters.jobsRun} run / {status.counters.jobsFailed} failed
				{#if status.counters.jobsDropped}/ {status.counters.jobsDropped} dropped{/if}
			{:else}
				Reading the board…
			{/if}
		</p>

		{#if lastJob?.stage}
			<p class="text-sm text-base-content/60">
				last session: {lastJob.stage}
				· lock said {stateName(lastJob.lockStatus)}
				{#if lastJob.error}· {explainEqivaError(lastJob.error)}{/if}
				{#if lastJob.bleRssi !== undefined}· BLE {lastJob.bleRssi} dBm{/if}
			</p>
		{/if}

		<div class="flex flex-wrap gap-2">
			<button class="btn btn-primary" type="button" disabled={busy !== '' || !canActuate}
				onclick={() => act('lock')}>
				{#if busy === 'lock'}
					<span class="loading loading-spinner loading-xs"></span>
				{/if}
				Lock
			</button>
			<button class="btn btn-secondary" type="button" disabled={busy !== '' || !canActuate}
				onclick={() => act('unlock')}>
				{#if busy === 'unlock'}
					<span class="loading loading-spinner loading-xs"></span>
				{/if}
				Unlock
			</button>
			<button class="btn btn-ghost" type="button" disabled={busy !== ''} onclick={() => readState()}>
				{#if busy === 'read'}
					<span class="loading loading-spinner loading-xs"></span>
				{/if}
				Read state
			</button>
		</div>

		{#if note}
			<p class="text-sm" role="status">{note}</p>
		{/if}
		{#if error}
			<p class="text-sm text-error" role="alert">{error}</p>
		{/if}
		{#if blockedBecause}
			<p class="text-sm text-base-content/60">Lock/Unlock are disabled: {blockedBecause}.</p>
		{/if}
	</div>
</div>
