<script lang="ts">
	import { onMount } from 'svelte';
	import {
		getEqivaStatus,
		eqivaPollInterval,
		eqivaPersistentLink,
		type EqivaStatus
	} from '$lib/services/eqiva';
	import { judgePollInterval, pollIntervalSaved, pollIntervalShown } from '$lib/utils/pollInterval';
	import { confirm } from '$lib/stores/confirm.svelte';

	let status = $state<EqivaStatus | null>(null);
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

	const interval = $derived(judgePollInterval(intervalText, intervalBusy));
	const shownInterval = $derived(intervalApplied ?? status?.pollIntervalSec ?? null);
	const intervalSaved = $derived(
		intervalApplied === null ? '' : pollIntervalSaved(intervalApplied)
	);
	const presets = [0, 300, 3600] as const;

	async function refresh(notify = false): Promise<EqivaStatus | null> {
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

	/** Take the interval from the board the first time, then never fight the keyboard. */
	function syncInterval() {
		if (intervalApplied === null && intervalText === '' && status) {
			intervalText = String(status.pollIntervalSec);
		}
	}

	async function applyPersistentLink(enabled: boolean): Promise<boolean> {
		if (persistentBusy) return false;
		if (enabled) {
			const ok = await confirm({
				title: 'Enable persistent Bluetooth link?',
				message:
					'Keeps the lock’s Bluetooth radio connected between jobs, draining batteries faster and blocking the vendor phone app and other controllers.',
				confirmLabel: 'Enable persistent link',
				danger: true
			});
			if (!ok) return false;
		}
		persistentBusy = true;
		persistentError = '';
		persistentSaved = '';
		try {
			const ack = await eqivaPersistentLink(enabled);
			const applied = ack.persistentLink ?? enabled;
			await refresh(true);
			persistentSaved = applied
				? 'Persistent link enabled. It will be used on the next lock session.'
				: 'Persistent link disabled.';
			return true;
		} catch (err) {
			persistentError =
				err instanceof Error ? err.message : 'The board did not accept the persistent-link setting.';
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
			await refresh(true);
		} catch (err) {
			intervalError = err instanceof Error ? err.message : 'The board did not accept the interval.';
		} finally {
			intervalBusy = false;
		}
	}

	function applyPreset(preset: number) {
		intervalText = String(preset);
		void applyInterval();
	}

	onMount(() => {
		void refresh().then(syncInterval);
		const onExternalRefresh = () => void refresh().then(syncInterval);
		window.addEventListener('eqiva:refresh', onExternalRefresh);
		return () => window.removeEventListener('eqiva:refresh', onExternalRefresh);
	});
</script>

{#if statusError && !status}
	<div class="panel panel-pad" role="alert">
		<p class="alert alert-warning py-2 text-sm mb-0"><span>{statusError}</span></p>
	</div>
{/if}

{#if status?.registered}
	<div class="panel panel-pad flex flex-col gap-3.5">
		<div>
			<h2 class="panel-title">Reading the lock on its own</h2>
			<p class="panel-sub">
				How often the board reads the lock&rsquo;s position. Never moves the bolt; each
				session costs about 3 seconds of radio.
			</p>
		</div>
		<div class="field w-full max-w-md">
			<label class="field-label" for="eqiva-poll">Poll every (seconds, 0 = never)</label>
			<input
				id="eqiva-poll"
				type="text"
				inputmode="numeric"
				class="input font-mono"
				bind:value={intervalText}
				disabled={intervalBusy}
				onkeydown={(e) => e.key === 'Enter' && applyInterval()}
			/>
			<div class="flex flex-col gap-1 text-xs sm:flex-row sm:justify-between sm:gap-3">
				<span class={interval.valid ? 'text-muted' : 'text-bad'}>{interval.note}</span>
				<span class="shrink-0 text-muted">{pollIntervalShown(shownInterval)}</span>
			</div>
		</div>
		<div class="flex flex-wrap items-center gap-2">
			<button
				type="button"
				class="btn btn-sm btn-primary"
				disabled={intervalBusy || !interval.valid || shownInterval === interval.seconds}
				onclick={applyInterval}
			>
				{#if intervalBusy}
					<span class="loading-spinner loading-xs"></span>
				{/if}
				Apply
			</button>
			{#each presets as preset (preset)}
				<button
					type="button"
					class="btn btn-sm {shownInterval === preset ? 'btn-outline font-semibold' : 'btn-ghost'}"
					aria-pressed={shownInterval === preset}
					disabled={intervalBusy || shownInterval === preset}
					onclick={() => applyPreset(preset)}
				>
					{preset === 0 ? 'Off' : preset === 300 ? '5 min' : '1 h'}
				</button>
			{/each}
		</div>
		{#if intervalError}
			<div class="alert alert-error py-2 text-sm" role="alert">
				<span>{intervalError}</span>
			</div>
		{:else if intervalSaved}
			<p class="text-xs text-ok" role="status">{intervalSaved}</p>
		{/if}
	</div>

	<div class="panel panel-pad flex flex-col gap-3.5">
		<div>
			<h2 class="panel-title">Persistent Bluetooth link</h2>
			<p class="panel-sub">
				Keep the Bluetooth link open between jobs so reads and commands skip connecting.
				Off by default; applies on the next lock session.
			</p>
		</div>
		<div class="alert alert-warning flex-col items-start gap-2 py-2 text-sm" role="alert">
			<span>
				<strong>Battery drain:</strong> the radio stays connected continuously, significantly
				shortening battery life.
			</span>
			<span>
				<strong>No phone-app backup:</strong> the lock accepts only one Bluetooth connection at a
				time. While the board holds it, the vendor phone app and other controllers cannot connect.
			</span>
		</div>
		<label class="switch-row">
			<div>
				<p class="switch-row-title">
					{persistentLink ? 'Persistent link enabled' : 'Persistent link disabled'}
				</p>
				<p class="switch-row-sub">Applies from the next lock session.</p>
			</div>
			<input
				type="checkbox"
				class="switch"
				checked={persistentLink}
				disabled={persistentBusy}
				onchange={handlePersistentChange}
			/>
		</label>
		{#if persistentError}
			<div class="alert alert-error py-2 text-sm" role="alert">
				<span>{persistentError}</span>
			</div>
		{:else if persistentSaved}
			<p class="text-xs text-ok" role="status">{persistentSaved}</p>
		{/if}
	</div>
{/if}
