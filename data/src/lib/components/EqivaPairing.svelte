<script lang="ts">
	import { onMount, onDestroy } from 'svelte';
	import {
		getEqivaStatus,
		eqivaPair,
		explainEqivaError,
		type EqivaStatus
	} from '$lib/services/eqiva';
	import { decodeQrFromPhoto, QrImageError } from '$lib/utils/qrDecode';
	import { describeKeyCard } from '$lib/utils/keyCard';

	let status = $state<EqivaStatus | null>(null);
	let code = $state('');
	let scanStage = $state<'idle' | 'reading'>('idle');
	let busy = $state(false);
	let message = $state('');
	let messageKind = $state<'info' | 'success' | 'error'>('info');
	let replaceConfirmed = $state(false);
	let statusError = $state('');

	const preview = $derived(code.trim() === '' ? null : describeKeyCard(code));
	const registered = $derived(status?.registered ?? false);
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

	async function refresh(notify = true): Promise<EqivaStatus | null> {
		try {
			const next = await getEqivaStatus();
			status = next;
			statusError = '';
			if (notify) window.dispatchEvent(new Event('eqiva:refresh'));
			return next;
		} catch (err) {
			statusError = err instanceof Error ? err.message : 'Could not read the board status.';
			return null;
		}
	}

	async function handlePhoto(event: Event) {
		const input = event.target as HTMLInputElement;
		const photo = input.files?.[0];
		// Let the same card be photographed twice in a row.
		input.value = '';
		if (!photo) {
			return;
		}
		scanStage = 'reading';
		note('Looking for a QR code in that photo…');
		try {
			const result = await decodeQrFromPhoto(photo);
			if (result.text === null) {
				note(
					'No QR code found in that photo. Fill the frame with the card, tap the screen to focus, and shoot again. You can also paste the code below.',
					'error'
				);
				return;
			}
			code = result.text.trim();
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
	 * Follow the registration the board is running.
	 *
	 * The worker stages a pending record before it touches the radio, so
	 * `pendingPairing` says a session is in flight. The verdict only comes from a
	 * job that started *after* we asked - `lastJob` may still be describing an
	 * earlier pairing attempt, and reporting its error as if it were ours is the
	 * same misattribution the bench script had to be fixed for.
	 */
	function watchPairing(baseJobs: number) {
		stopPolling();
		// A real registration measured 10.8 s end to end; allow for a lock that
		// has gone quiet and needs several scan passes.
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
				note('Queued; waiting for the worker to start.');
				if (Date.now() > deadline) {
					stopPolling();
					busy = false;
					note('The worker never started the registration.', 'error');
				}
				return;
			}
			// Verdict comes from the pairing job itself, never from the stored
			// credential alone: re-registering over an existing credential that
			// then fails leaves the old record in place, and reading
			// `credentialConfirmed` as the answer would report a success that
			// never happened.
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
				note('The registration did not finish in time. The lock may have stopped advertising.', 'error');
				return;
			}
			note(`Registering: ${describeStage(next)}…`);
		}, 1500);
	}

	function describeStage(next: EqivaStatus): string {
		// Names come from eqiva::stageName(); 'session-init' has a hyphen there.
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
		if (!canRegister || preview?.ok !== true) {
			return;
		}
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
			note('Registration queued; the lock should be in pairing mode now.');
			watchPairing(baseJobs);
		} catch (err) {
			busy = false;
			note(err instanceof Error ? err.message : 'The registration request failed.', 'error');
		}
	}

	onMount(() => {
		// The page can be reloaded while the camera app owns the screen, which on
		// iOS is common. The board holds the truth, so a fresh page picks the
		// registration up instead of losing it.
		void refresh(false).then((next) => {
			if (next && (next.pairingInProgress ?? next.pendingPairing)) {
				busy = true;
				watchPairing((next.counters?.jobsRun ?? 0) - 1);
			}
		});
		const onExternalRefresh = () => void refresh(false);
		window.addEventListener('eqiva:refresh', onExternalRefresh);
		return () => {
			window.removeEventListener('eqiva:refresh', onExternalRefresh);
			stopPolling();
		};
	});

	onDestroy(stopPolling);
</script>

<div class="panel panel-pad flex flex-col gap-3.5">
	<div>
		<h2 class="panel-title">Register a lock</h2>
		<p class="panel-sub">
			Scan the Key Card QR with the phone camera, within a metre or two of the lock.
		</p>
	</div>

	{#if statusError}
		<div class="alert alert-warning py-2 text-sm" role="alert">
			<span class="min-w-0 flex-1">{statusError}</span>
			<button type="button" class="btn btn-sm shrink-0" onclick={() => refresh()}>Retry</button>
		</div>
	{:else if status === null}
		<div class="text-sm text-muted" role="status">Reading the board status…</div>
	{:else if status.pendingPairing}
		<div class="alert alert-warning py-2 text-sm" role="alert">
			<span>Registration hasn&rsquo;t been confirmed by the lock.</span>
		</div>
	{:else if status.registered}
		<div class="alert alert-info py-2 text-sm flex-col items-start gap-1">
			<span class="font-medium">Registered: {status.address} &middot; user id {status.userId ?? '?'}</span>
			<span>
				{status.credentialConfirmed
					? 'Credential confirmed. Registering again would take another user slot in the lock.'
					: 'Credential not confirmed — the lock may not have stored it.'}
			</span>
			{#if status.credentialSuspect}
				<span class="text-error">The lock has rejected this credential. It must be registered again.</span>
			{/if}
		</div>
	{:else}
		<div class="alert py-2 text-sm">
			<span>No lock registered yet.</span>
		</div>
	{/if}

	<ol class="list-decimal space-y-1 pl-5 text-[12.5px] text-muted">
		<li>Hold the lock's button until it signals pairing mode.</li>
		<li>Scan the Key Card, then Register.</li>
		<li>Wait about ten seconds; the lock beeps when it accepts.</li>
	</ol>

	<div class="flex flex-col gap-2">
		<button
			type="button"
			class="btn btn-primary btn-sm self-start"
			disabled={scanStage === 'reading' || busy}
			onclick={() => fileInput?.click()}
		>
			{#if scanStage === 'reading'}
				<span class="loading-spinner loading-xs"></span>
			{/if}
			{scanStage === 'reading' ? 'Reading the photo…' : 'Scan Key Card'}
		</button>
		<!-- capture="environment" is what makes the OS open its camera sheet
		     instead of a file picker, and it needs no HTTPS permission, which a
		     captive portal over http:// cannot get. Rear camera only: a mirrored
		     front-camera image does not decode. -->
		<input
			bind:this={fileInput}
			type="file"
			accept="image/*"
			capture="environment"
			class="hidden"
			onchange={handlePhoto}
		/>
	</div>

	<div class="field">
		<label class="field-label" for="eqiva-card">Or paste the Key Card code</label>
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
	</div>

	{#if preview}
		<div class="text-xs {preview.ok ? 'text-ok' : 'text-bad'} font-mono break-all" role="status">
			{preview.ok
				? `lock ${preview.address}${preview.serial ? ` · serial ${preview.serial}` : ''}`
				: preview.error}
		</div>
	{/if}

	{#if status?.registered}
		<label class="flex cursor-pointer items-start gap-2 text-xs text-muted">
			<input type="checkbox" class="checkbox mt-0.5" bind:checked={replaceConfirmed} />
			<span>Register anyway and take another user slot in the lock</span>
		</label>
	{/if}

	<button type="button" class="btn btn-primary btn-sm self-start" disabled={!canRegister} onclick={handleRegister}>
		{#if busy}
			<span class="loading-spinner loading-xs"></span>
		{/if}
		{busy ? 'Registering…' : 'Register'}
	</button>

	{#if message}
		<div
			class="alert {messageKind === 'error' ? 'alert-error' : messageKind === 'success' ? 'alert-success' : 'alert-info'} py-2 text-sm"
			role={messageKind === 'error' ? 'alert' : 'status'}
		>
			<span>{message}</span>
		</div>
	{/if}

	{#if status && status.lastJob.stage !== 'none'}
		<details class="subpanel">
			<summary class="text-xs font-semibold text-muted">Pairing diagnostics</summary>
			<div class="mt-2 font-mono text-xs leading-relaxed text-muted break-all">
				last job: {status.lastJob.stage}/{status.lastJob.error} &middot; {status.lastJob.timingsMs.total} ms
				{status.lastJob.bleRssi !== undefined ? `· ${status.lastJob.bleRssi} dBm` : ''}
			</div>
		</details>
	{/if}
</div>
