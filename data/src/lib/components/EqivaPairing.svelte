<script lang="ts">
	import { onMount, onDestroy } from 'svelte';
	import { eqivaPair, explainEqivaError, type EqivaStatus } from '$lib/services/eqiva';
	import { eqivaStatusState, refreshEqivaStatus } from '$lib/stores/eqivaStatus.svelte';
	import { decodeQrFromPhoto, QrImageError } from '$lib/utils/qrDecode';
	import { describeKeyCard } from '$lib/utils/keyCard';
	import UiIcon from './UiIcon.svelte';
	import ResetLockCard from './ResetLockCard.svelte';

	const status = $derived(eqivaStatusState.status);
	const statusError = $derived(eqivaStatusState.error);
	let code = $state('');
	let scanStage = $state<'idle' | 'reading'>('idle');
	let busy = $state(false);
	let message = $state('');
	let messageKind = $state<'info' | 'success' | 'error'>('info');
	let replaceConfirmed = $state(false);
	let manualOpen = $state(false);

	const preview = $derived(code.trim() === '' ? null : describeKeyCard(code));
	const registered = $derived(status?.registered ?? false);
	const healthyRegistered = $derived(
		Boolean(status?.registered && status.credentialConfirmed && !status.credentialSuspect && !status.pendingPairing)
	);
	const canRegister = $derived(
		code.trim() !== '' && preview?.ok === true && !busy && (!registered || replaceConfirmed)
	);

	let timer: ReturnType<typeof setInterval> | undefined;
	let deadline = 0;
	let fileInput = $state<HTMLInputElement | undefined>();

	function note(text: string, kind: 'info' | 'success' | 'error' = 'info') {
		message = text;
		messageKind = kind;
	}

	async function refresh(force = false): Promise<EqivaStatus | null> {
		return refreshEqivaStatus({ force });
	}

	async function handlePhoto(event: Event) {
		const input = event.target as HTMLInputElement;
		const photo = input.files?.[0];
		input.value = '';
		if (!photo) return;
		scanStage = 'reading';
		note('Looking for a QR code in that photo…');
		try {
			const result = await decodeQrFromPhoto(photo);
			if (result.text === null) {
				note(
					'No QR code found. Fill the frame with the card and try again, or enter the code manually.',
					'error'
				);
				return;
			}
			code = result.text.trim();
			manualOpen = true;
			const described = describeKeyCard(code);
			if (described.ok) {
				note(
					`Read the Key Card: lock ${described.address}${described.serial ? `, serial ${described.serial}` : ''}.`,
					'success'
				);
			} else {
				note(described.error ?? 'That code is not a Key Card payload.', 'error');
			}
		} catch (err) {
			note(err instanceof QrImageError ? err.message : 'The photo could not be processed.', 'error');
		} finally {
			scanStage = 'idle';
		}
	}

	function stopPolling() {
		if (timer !== undefined) {
			clearInterval(timer);
			timer = undefined;
		}
	}

	/**
	 * Follow the registration the board is running. Verdicts come from the pairing job
	 * that started after our request, never from the stored credential alone.
	 */
	function watchPairing(baseJobs: number) {
		stopPolling();
		deadline = Date.now() + 120000;
		timer = setInterval(async () => {
			const next = await refresh();
			if (next === null) {
				if (Date.now() > deadline) {
					stopPolling();
					busy = false;
					note('Lost contact with the board while registering.', 'error');
				}
				return;
			}
			if (next.pairingInProgress ?? next.pendingPairing) {
				if (Date.now() > deadline) {
					stopPolling();
					busy = false;
					note('The board has not confirmed the registration.', 'error');
					return;
				}
				note(`Registering: ${describeStage(next)}…`);
				return;
			}
			if (next.counters.jobsRun === baseJobs) {
				if (Date.now() > deadline) {
					stopPolling();
					busy = false;
					note('The worker never started the registration.', 'error');
				} else {
					note('Queued; waiting for the worker to start.');
				}
				return;
			}
			if (next.lastJob.trigger === 2) {
				stopPolling();
				busy = false;
				if (next.lastJob.error === 'ok' && next.credentialConfirmed) {
					replaceConfirmed = false;
					note(
						`Registered. The lock assigned user id ${next.userId ?? '?'}${next.address ? ` at ${next.address}` : ''}. ` +
							`Session ${next.lastJob.timingsMs.total} ms.`,
						'success'
					);
					return;
				}
				if (next.lastJob.error !== 'ok') {
					note(explainEqivaError(next.lastJob.error), 'error');
					return;
				}
				note(
					'The pairing session completed but the lock did not confirm the credential. Check the code against the card.',
					'error'
				);
				return;
			}
			if (Date.now() > deadline) {
				stopPolling();
				busy = false;
				note('Registration timed out. The lock may have stopped advertising.', 'error');
				return;
			}
			note(`Registering: ${describeStage(next)}…`);
		}, 1500);
	}

	function describeStage(next: EqivaStatus): string {
		switch (next.lastJob.stage) {
			case 'none':
				return 'waiting for the worker';
			case 'radio':
				return 'starting Bluetooth';
			case 'scan':
				return 'looking for the lock';
			case 'connect':
				return 'connecting';
			case 'discover':
			case 'subscribe':
				return 'setting up the link';
			case 'session-init':
			case 'write':
			case 'response':
				return 'authenticating';
			case 'command':
				return 'the lock is answering';
			case 'close':
			case 'disconnect':
				return 'closing the session';
			default:
				return next.lastJob.stage;
		}
	}

	async function handleRegister() {
		if (!canRegister || preview?.ok !== true) return;
		const baseJobs = status?.counters.jobsRun ?? 0;
		busy = true;
		note('Queuing the registration…');
		try {
			const ack = await eqivaPair(code.trim(), undefined, replaceConfirmed);
			if (!ack.success || ack.queued !== true) {
				busy = false;
				note(ack.message ?? ack.error ?? 'The board did not accept the code.', 'error');
				return;
			}
			note('Registration queued; put the lock in pairing mode if you have not already.');
			watchPairing(baseJobs);
		} catch (err) {
			busy = false;
			note(err instanceof Error ? err.message : 'The registration request failed.', 'error');
		}
	}

	onMount(() => {
		void refresh().then((next) => {
			if (next && (next.pairingInProgress ?? next.pendingPairing)) {
				busy = true;
				watchPairing((next.counters?.jobsRun ?? 0) - 1);
			}
		});
		return stopPolling;
	});

	onDestroy(stopPolling);
</script>

{#snippet registerTools(primary: boolean)}
	<div class="flex flex-wrap items-center gap-2">
		<button
			type="button"
			class="btn {primary ? 'btn-primary btn-lg' : 'btn-sm'}"
			disabled={scanStage === 'reading' || busy}
			onclick={() => fileInput?.click()}
		>
			{#if scanStage === 'reading'}
				<span class="loading-spinner loading-xs"></span>
			{:else}
				<UiIcon name="scan-card" size={18} />
			{/if}
			{scanStage === 'reading' ? 'Reading photo…' : code ? 'Scan another card' : 'Scan Key Card'}
		</button>
		<input
			bind:this={fileInput}
			type="file"
			accept="image/*"
			capture="environment"
			class="hidden"
			onchange={handlePhoto}
		/>
		<details class="disclosure min-w-0 flex-1 basis-full border-t-0" bind:open={manualOpen}>
			<summary class="!min-h-0 !py-2 text-xs font-medium text-muted">
				Enter code manually
			</summary>
			<div class="disclosure-body space-y-2">
				<label class="sr-only" for="eqiva-card">Key Card code</label>
				<textarea
					id="eqiva-card"
					class="textarea font-mono text-xs"
					rows="2"
					placeholder="M001A221844E2K…"
					bind:value={code}
					disabled={busy}
					autocomplete="off"
					autocapitalize="characters"
					{...{ autocorrect: 'off' }}
					spellcheck="false"
				></textarea>
				{#if preview}
					<div class="break-all font-mono text-xs {preview.ok ? 'text-ok' : 'text-bad'}" role="status">
						{preview.ok
							? `lock ${preview.address}${preview.serial ? ` · serial ${preview.serial}` : ''}`
							: preview.error}
					</div>
				{/if}
			</div>
		</details>
	</div>

	{#if code.trim()}
		<div class="mt-3 space-y-3">
			{#if registered}
				<label class="flex cursor-pointer items-start gap-2 text-xs text-muted">
					<input type="checkbox" class="checkbox mt-0.5" bind:checked={replaceConfirmed} />
					<span>
						Replace existing credential
						<span class="block text-[11.5px]">Uses another user slot on the lock.</span>
					</span>
				</label>
			{/if}
			<button
				type="button"
				class="btn {primary ? 'btn-primary btn-lg' : 'btn-primary'}"
				disabled={!canRegister}
				onclick={handleRegister}
			>
				{#if busy}
					<span class="loading-spinner loading-xs"></span>
				{/if}
				{busy ? 'Registering…' : 'Register'}
			</button>
		</div>
	{/if}

	{#if message}
		<div
			class="alert {messageKind === 'error'
				? 'alert-error'
				: messageKind === 'success'
					? 'alert-success'
					: 'alert-info'} mt-3 py-2 text-xs"
			role={messageKind === 'error' ? 'alert' : 'status'}
		>
			<span class="min-w-0">{message}</span>
		</div>
	{/if}

	{#if status && status.lastJob.stage !== 'none'}
		<details class="disclosure mt-1">
			<summary class="!min-h-0 !py-2 text-xs font-medium text-muted">Pairing diagnostics</summary>
			<div class="disclosure-body font-mono text-xs leading-relaxed text-muted break-all">
				last job: {status.lastJob.stage}/{status.lastJob.error} &middot; {status.lastJob.timingsMs.total} ms
				{status.lastJob.bleRssi !== undefined ? `· ${status.lastJob.bleRssi} dBm` : ''}
			</div>
		</details>
	{/if}
{/snippet}

{#if statusError && !status}
	<div class="panel panel-pad" role="alert">
		<p class="alert alert-warning py-2 text-sm">
			<span class="min-w-0 flex-1">{statusError}</span>
			<button type="button" class="btn btn-sm shrink-0" disabled={eqivaStatusState.loading} onclick={() => refresh(true)}>Retry</button>
		</p>
	</div>
{:else if status === null}
	<div class="panel panel-pad flex items-center gap-2 text-sm text-muted" role="status">
		<span class="loading-spinner loading-sm"></span>
		Reading lock status…
	</div>
{:else if healthyRegistered}
	<section class="panel px-4" aria-label="Lock registration">
		<div class="flex items-center gap-3 py-3.5">
			<UiIcon name="check-circle" size={22} class="text-ok" />
			<div class="min-w-0 flex-1">
				<h2 class="text-sm font-semibold">Registered</h2>
				<p class="truncate font-mono text-xs text-muted">
					{status.address || 'No address'} · User {status.userId ?? '?'}
				</p>
			</div>
		</div>
		<details class="disclosure">
			<summary>Manage lock</summary>
			<div class="disclosure-body space-y-4">
				<p class="text-xs text-muted">
					Credentials are stored on this board. Registering again takes another user slot on the lock.
				</p>
				<details class="disclosure">
					<summary class="!min-h-0 !py-2">Register again</summary>
					<div class="disclosure-body">
						{@render registerTools(false)}
					</div>
				</details>
				<ResetLockCard />
			</div>
		</details>
	</section>
{:else}
	<section class="panel space-y-4 p-4" aria-label="Lock registration">
		{#if status.pendingPairing}
			<div class="alert alert-warning py-2 text-sm" role="alert">
				Registration hasn&rsquo;t been confirmed by the lock.
			</div>
		{:else if status.registered}
			<div class="alert {status.credentialSuspect ? 'alert-error' : 'alert-warning'} py-2 text-sm" role="alert">
				<span class="font-semibold">Registered: {status.address} · User {status.userId ?? '?'}</span>
				<span>
					{status.credentialSuspect
						? 'The lock rejected this credential. Register it again.'
						: 'Credential not confirmed — the lock may not have stored it.'}
				</span>
			</div>
		{/if}

		{#if !status.registered && !status.pendingPairing}
			<div>
				<h2 class="panel-title">Register a lock</h2>
				<ol class="mt-3 grid list-none gap-2.5 p-0 md:grid-cols-3 md:gap-4">
					<li class="flex items-start gap-2.5 text-xs leading-normal text-muted"><span class="inline-flex size-[22px] flex-none items-center justify-center rounded-full bg-primary/10 text-[11px] font-bold text-primary">1</span><span><strong class="block text-[12.5px] font-semibold text-base-content">Pairing mode</strong>Hold the lock button until it signals.</span></li>
					<li class="flex items-start gap-2.5 text-xs leading-normal text-muted"><span class="inline-flex size-[22px] flex-none items-center justify-center rounded-full bg-primary/10 text-[11px] font-bold text-primary">2</span><span><strong class="block text-[12.5px] font-semibold text-base-content">Scan Key Card</strong>Use the card QR or enter its code.</span></li>
					<li class="flex items-start gap-2.5 text-xs leading-normal text-muted"><span class="inline-flex size-[22px] flex-none items-center justify-center rounded-full bg-primary/10 text-[11px] font-bold text-primary">3</span><span><strong class="block text-[12.5px] font-semibold text-base-content">Register</strong>Wait about 10 seconds for the lock beep.</span></li>
				</ol>
			</div>
		{/if}

		{@render registerTools(!status.registered)}

		{#if status.registered}
			<details class="disclosure">
				<summary>Manage lock</summary>
				<div class="disclosure-body">
					<ResetLockCard />
				</div>
			</details>
		{/if}
	</section>
{/if}
