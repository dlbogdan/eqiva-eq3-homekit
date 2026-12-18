<script lang="ts">
	import { onMount, onDestroy } from 'svelte';
	import { getEqivaStatus, eqivaPair, eqivaPollInterval, eqivaPersistentLink, explainEqivaError, type EqivaStatus } from '$lib/services/eqiva';
	import { decodeQrFromPhoto, QrImageError } from '$lib/utils/qrDecode';
	import { describeKeyCard } from '$lib/utils/keyCard';
	import { judgePollInterval, pollIntervalSaved, pollIntervalShown } from '$lib/utils/pollInterval';

	let status = $state<EqivaStatus | null>(null);
	let code = $state('');
	let scanStage = $state<'idle' | 'reading'>('idle');
	let busy = $state(false);
	let message = $state('');
	let failure = $state(false);
	let replaceConfirmed = $state(false);
	let statusError = $state('');

	// The poll interval is edited here, so it is kept here as text: the board's answer
	// may lag a save by a refresh, and a number input fed from that answer can undo
	// what was just typed.
	let intervalText = $state('');
	let intervalApplied = $state<number | null>(null);
	let intervalBusy = $state(false);
	let intervalError = $state('');

	let persistentBusy = $state(false);
	let persistentError = $state('');
	let persistentSaved = $state('');
	const persistentLink = $derived(status?.persistentLink ?? false);

	const preview = $derived(code.trim() === '' ? null : describeKeyCard(code));
	const registered = $derived(status?.registered ?? false);
	const canRegister = $derived(
		code.trim() !== '' && preview?.ok === true && !busy && (!registered || replaceConfirmed),
	);
	const interval = $derived(judgePollInterval(intervalText, intervalBusy));
	const shownInterval = $derived(intervalApplied ?? status?.pollIntervalSec ?? null);
	const intervalSaved = $derived(
		intervalApplied === null ? '' : pollIntervalSaved(intervalApplied),
	);

	let timer: ReturnType<typeof setInterval> | undefined;
	let deadline = 0;
	let fileInput = $state<HTMLInputElement | undefined>();

	function note(text: string, isError = false) {
		message = text;
		failure = isError;
	}

	async function refresh(): Promise<EqivaStatus | null> {
		try {
			const next = await getEqivaStatus();
			status = next;
			statusError = '';
			return next;
		} catch (err) {
			statusError = err instanceof Error ? err.message : 'Could not read the board status.';
			return null;
		}
	}

	/** Take the interval from the board the first time, then never fight the keyboard. */
	function syncInterval() {
		if (intervalApplied === null && intervalText === '' && status) {
			intervalText = String(status.pollIntervalSec);
		}
	}

	const persistentWarning =
		'1. Battery drain: the lock\'s Bluetooth radio stays connected continuously, which will ' +
		'drain its batteries much faster.\n\n' +
		'2. No phone-app backup: the lock accepts only one Bluetooth connection at a time. While ' +
		'this board holds the link, the vendor phone app (and any other controller) cannot connect ' +
		'to lock or unlock the door, so you cannot use the phone app as a backup.';

	async function applyPersistentLink(enabled: boolean): Promise<boolean> {
		if (persistentBusy) return false;
		if (enabled && !confirm(`Enable persistent Bluetooth link?\n\n${persistentWarning}\n\nEnable anyway?`)) {
			return false;
		}
		persistentBusy = true;
		persistentError = '';
		persistentSaved = '';
		try {
			const ack = await eqivaPersistentLink(enabled);
			const applied = ack.persistentLink ?? enabled;
			await refresh();
			persistentSaved = applied
				? 'Persistent link enabled. It will be used on the next lock session.'
				: 'Persistent link disabled.';
			return true;
		} catch (err) {
			persistentError = err instanceof Error ? err.message : 'The board did not accept the persistent-link setting.';
			return false;
		} finally {
			persistentBusy = false;
		}
	}

	function handlePersistentChange(event: Event) {
		const input = event.currentTarget as HTMLInputElement;
		const wanted = input.checked;
		void applyPersistentLink(wanted).then((ok) => {
			if (!ok) input.checked = persistentLink;
		});
	}

	async function applyInterval() {
		if (intervalBusy || !interval.valid) {
			return;
		}
		const wanted = interval.seconds;
		if (shownInterval === wanted) {
			return;
		}
		intervalBusy = true;
		intervalError = '';
		try {
			const ack = await eqivaPollInterval(wanted);
			intervalApplied = ack.pollIntervalSec ?? wanted;
			await refresh();
		} catch (err) {
			intervalError = err instanceof Error ? err.message : 'The board did not accept the interval.';
		} finally {
			intervalBusy = false;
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
		note('Looking for a QR code in that photo\u2026');
		try {
			const result = await decodeQrFromPhoto(photo);
			if (result.text === null) {
				note(
					'No QR code found in that photo. Fill the frame with the card, tap the screen to focus, and shoot again. You can also paste the code below.',
					true,
				);
				return;
			}
			code = result.text.trim();
			const described = describeKeyCard(code);
			if (described.ok) {
				note(`Read the Key Card: lock ${described.address}${described.serial ? `, serial ${described.serial}` : ''}.`);
			} else {
				note(described.error ?? 'That code is not a Key Card payload.', true);
			}
		} catch (err) {
			note(err instanceof QrImageError ? err.message : 'The photo could not be processed.', true);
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
					note('Lost contact with the board while registering.', true);
				}
				return;
			}
			if (next.pairingInProgress ?? next.pendingPairing) {
				if (Date.now() > deadline) {
					stopPolling();
					busy = false;
					note('The board has not confirmed the registration.', true);
					return;
				}
				note(`Registering: ${describeStage(next)}\u2026`);
				return;
			}
			if (next.counters.jobsRun === baseJobs) {
				note('Queued; waiting for the worker to start.');
				if (Date.now() > deadline) {
					stopPolling();
					busy = false;
					note('The worker never started the registration.', true);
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
					);
					return;
				}
				if (next.lastJob.error !== 'ok') {
					note(explainEqivaError(next.lastJob.error), true);
					return;
				}
				note(
					'The pairing session completed but the lock did not confirm the credential. Check the code against the card.',
					true,
				);
				return;
			}
			if (Date.now() > deadline) {
				stopPolling();
				busy = false;
				note('The registration did not finish in time. The lock may have stopped advertising.', true);
				return;
			}
			note(`Registering: ${describeStage(next)}\u2026`);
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
		failure = false;
		note('Queuing the registration\u2026');
		try {
			const ack = await eqivaPair(code.trim(), undefined, replaceConfirmed);
			if (!ack.success || ack.queued !== true) {
				busy = false;
				note(ack.message ?? ack.error ?? 'The board did not accept the code.', true);
				return;
			}
			note('Registration queued; the lock should be in pairing mode now.');
			watchPairing(baseJobs);
		} catch (err) {
			busy = false;
			note(err instanceof Error ? err.message : 'The registration request failed.', true);
		}
	}

	onMount(() => {
		// The page can be reloaded while the camera app owns the screen, which on
		// iOS is common. The board holds the truth, so a fresh page picks the
		// registration up instead of losing it.
		void refresh().then((next) => {
			syncInterval();
			if (next && (next.pairingInProgress ?? next.pendingPairing)) {
				busy = true;
				watchPairing((next.counters?.jobsRun ?? 0) - 1);
			}
		});
	});

	onDestroy(stopPolling);
</script>

<div class="card bg-base-100 shadow-md">
	<div class="card-body gap-3">
		<h3 class="card-title text-xl justify-center">Register a lock</h3>
		<p class="text-base-content/70 text-sm">
			Scans the Key Card QR with the phone camera. Keep the board within a metre or two of the lock.
		</p>

		{#if statusError}
			<div class="alert alert-warning py-2 text-sm">
				<span>{statusError}</span>
			</div>
		{:else if status === null}
			<div class="text-sm text-base-content/60">Reading the board status\u2026</div>
		{:else if status.pendingPairing}
			<div class="alert alert-warning py-2 text-sm">
				<span>Registration hasn&rsquo;t been confirmed by the lock.</span>
			</div>
		{:else if status.registered}
			<div class="alert alert-info py-2 text-sm flex flex-col items-start gap-1">
				<span class="font-medium">Registered: {status.address} &middot; user id {status.userId ?? '?'}</span>
				<span>
					{status.credentialConfirmed
						? 'Credential confirmed. Registering again would take another user slot in the lock.'
						: 'Credential not confirmed \u2014 the lock may not have stored it.'}
				</span>
				{#if status.credentialSuspect}
					<span class="text-error">The lock has rejected this credential. It must be registered again.</span>
				{/if}
			</div>
		{:else}
			<div class="alert py-2 text-sm bg-base-200 border border-base-300">
				<span>No lock registered yet.</span>
			</div>
		{/if}

		<ol class="steps steps-vertical w-full text-sm">
			<li class="step step-primary">Hold the lock's button until it signals pairing mode.</li>
			<li class="step step-primary">Read the Key Card, then Register.</li>
			<li class="step">Wait about ten seconds; the lock beeps when it accepts.</li>
		</ol>

		<div class="flex flex-col gap-2">
			<button
				type="button"
				class="btn btn-primary btn-sm"
				disabled={scanStage === 'reading' || busy}
				onclick={() => fileInput?.click()}
			>
				{scanStage === 'reading' ? 'Reading the photo\u2026' : 'Scan Key Card'}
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

		<div class="form-control">
			<label class="label" for="eqiva-card">
				<span class="label-text">Or paste the Key Card code</span>
			</label>
			<textarea
				id="eqiva-card"
				class="textarea textarea-bordered textarea-sm w-full font-mono text-xs"
				rows="2"
				placeholder="M001A221844E2K&#8230;"
				bind:value={code}
				disabled={busy}
			></textarea>
		</div>

		{#if preview}
			<div class="text-xs {preview.ok ? 'text-success' : 'text-error'} font-mono break-all">
				{preview.ok
					? `lock ${preview.address}${preview.serial ? ` \u00b7 serial ${preview.serial}` : ''}`
					: preview.error}
			</div>
		{/if}

		{#if status?.registered}
			<label class="label cursor-pointer justify-start gap-2">
				<input type="checkbox" class="checkbox checkbox-xs" bind:checked={replaceConfirmed} />
				<span class="label-text text-xs">Register anyway and take another user slot in the lock</span>
			</label>
		{/if}

		<button type="button" class="btn btn-success btn-sm" disabled={!canRegister} onclick={handleRegister}>
			{busy ? 'Registering\u2026' : 'Register'}
		</button>

		{#if message}
			<div class="alert {failure ? 'alert-error' : 'alert-success'} py-2 text-sm">
				<span>{message}</span>
			</div>
		{/if}

		{#if status && status.lastJob.stage !== 'none'}
			<div class="text-[10px] opacity-60 font-mono break-all">
				last job: {status.lastJob.stage}/{status.lastJob.error} &middot; {status.lastJob.timingsMs.total} ms
				{status.lastJob.bleRssi !== undefined ? `· ${status.lastJob.bleRssi} dBm` : ''}
			</div>
		{/if}
	</div>
</div>

{#if status?.registered}
	<div class="card bg-base-100 shadow-md">
		<div class="card-body gap-3">
			<h3 class="card-title text-lg">Reading the lock on its own</h3>
			<p class="text-sm text-base-content/70">
				How often the board wakes the lock to read its position. This never moves the
				bolt; it only costs the lock a session of about 3 seconds of radio.
			</p>
			<div class="form-control w-full max-w-xs">
				<label class="label" for="eqiva-poll">
					<span class="label-text">Poll every (seconds, 0 = never)</span>
				</label>
				<input
					id="eqiva-poll"
					type="text"
					inputmode="numeric"
					class="input input-bordered input-sm w-full font-mono"
					bind:value={intervalText}
					disabled={intervalBusy}
					onkeydown={(e) => e.key === 'Enter' && applyInterval()}
				/>
				<div class="label">
					<span class="label-text-alt {interval.valid ? '' : 'text-error'}">{interval.note}</span>
					<span class="label-text-alt">{pollIntervalShown(shownInterval)}</span>
				</div>
			</div>
			<div class="flex gap-2">
				<button
					type="button"
					class="btn btn-sm btn-primary"
					disabled={intervalBusy || !interval.valid || shownInterval === interval.seconds}
					onclick={applyInterval}
				>
					Apply
				</button>
				{#each [0, 300, 3600] as preset (preset)}
					<button
						type="button"
						class="btn btn-sm btn-ghost"
						disabled={intervalBusy}
						onclick={() => { intervalText = String(preset); void applyInterval(); }}
					>
						{preset === 0 ? 'Off' : preset === 300 ? '5 min' : '1 h'}
					</button>
				{/each}
			</div>
			{#if intervalError}
				<div class="alert alert-error py-2 text-sm">
					<span>{intervalError}</span>
				</div>
			{:else if intervalSaved}
				<p class="text-xs text-success">{intervalSaved}</p>
			{/if}
		</div>
	</div>
{/if}

{#if status?.registered}
	<div class="card bg-base-100 shadow-md">
		<div class="card-body gap-3">
			<h3 class="card-title text-lg">Persistent Bluetooth link</h3>
			<p class="text-sm text-base-content/70">
				Keep the Bluetooth link open between jobs so status reads and commands skip connecting.
				Off by default; takes effect on the next lock session.
			</p>
			<div class="alert alert-warning py-2 text-sm flex flex-col items-start gap-2" role="alert">
				<span>
					<strong>Battery drain:</strong> the lock&rsquo;s radio stays connected continuously, which
					significantly shortens the batteries&rsquo; life.
				</span>
				<span>
					<strong>No phone-app backup:</strong> the lock accepts only one Bluetooth connection at a
					time. While this board holds the link, the vendor phone app (and any other controller)
					cannot connect to control the door.
				</span>
			</div>
			<label class="label cursor-pointer justify-start gap-3">
				<input
					type="checkbox"
					class="toggle toggle-warning toggle-sm"
					checked={persistentLink}
					disabled={persistentBusy}
					onchange={handlePersistentChange}
				/>
				<span class="label-text">
					{persistentLink ? 'Persistent link enabled' : 'Persistent link disabled'}
				</span>
			</label>
			{#if persistentError}
				<div class="alert alert-error py-2 text-sm">
					<span>{persistentError}</span>
				</div>
			{:else if persistentSaved}
				<p class="text-xs text-success">{persistentSaved}</p>
			{/if}
		</div>
	</div>
{/if}
