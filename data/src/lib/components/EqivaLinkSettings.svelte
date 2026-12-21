<script lang="ts">
	import { onMount } from 'svelte';
	import { eqivaPollInterval, eqivaPersistentLink, type EqivaStatus } from '$lib/services/eqiva';
	import { eqivaStatusState, refreshEqivaStatus } from '$lib/stores/eqivaStatus.svelte';
	import { judgePollInterval, pollIntervalSaved, pollIntervalShown } from '$lib/utils/pollInterval';
	import { confirm } from '$lib/stores/confirm.svelte';

	const status = $derived(eqivaStatusState.status);
	const statusError = $derived(eqivaStatusState.error);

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

	async function refresh(force = false): Promise<EqivaStatus | null> {
		return refreshEqivaStatus({ force });
	}

	/** Take the interval from the board the first time, then never fight the keyboard. */
	function syncInterval() {
		const current = eqivaStatusState.status;
		if (intervalApplied === null && intervalText === '' && current) {
			intervalText = String(current.pollIntervalSec);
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
		if (intervalBusy || !interval.valid) return;
		const wanted = interval.seconds;
		if (shownInterval === wanted) return;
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

	function summaryInterval(seconds: number | null) {
		if (seconds === null) return 'Auto-refresh';
		if (seconds === 0) return 'Auto-refresh off';
		if (seconds % 3600 === 0) return `Auto-refresh · ${seconds / 3600} h`;
		if (seconds % 60 === 0) return `Auto-refresh · ${seconds / 60} min`;
		return `Auto-refresh · ${seconds} s`;
	}

	onMount(() => {
		void refresh().then(syncInterval);
	});
</script>

{#if statusError && !status}
	<div class="panel panel-pad" role="alert">
		<div class="alert alert-warning mb-0 items-center py-2 text-sm">
			<span class="min-w-0 flex-1">{statusError}</span>
			<button
				type="button"
				class="btn btn-sm shrink-0"
				disabled={eqivaStatusState.loading}
				onclick={() => refresh(true)}
			>
				Retry
			</button>
		</div>
	</div>
{/if}

{#if status?.registered}
	<details class="disclosure panel px-4">
		<summary>
			Connection settings
			<span class="ml-auto text-xs font-normal text-muted">{summaryInterval(shownInterval)}</span>
		</summary>
		<div class="disclosure-body space-y-5">
			<section class="space-y-2.5" aria-labelledby="poll-heading">
				<div class="flex items-baseline justify-between gap-3">
					<h3 id="poll-heading" class="text-sm font-semibold">Auto-refresh</h3>
					<span class="text-[11.5px] text-muted">Applies immediately</span>
				</div>
				<div class="flex max-w-md flex-wrap gap-2">
					<div class="min-w-0 flex-1">
						<label class="sr-only" for="eqiva-poll">Poll interval in seconds (0 = never)</label>
						<input
							id="eqiva-poll"
							type="text"
							inputmode="numeric"
							class="input font-mono"
							bind:value={intervalText}
							disabled={intervalBusy}
							onkeydown={(e) => e.key === 'Enter' && applyInterval()}
						/>
					</div>
					<button
						type="button"
						class="btn btn-primary"
						disabled={intervalBusy || !interval.valid || shownInterval === interval.seconds}
						onclick={applyInterval}
					>
						{#if intervalBusy}<span class="loading-spinner loading-xs"></span>{/if}
						Apply
					</button>
				</div>
				<div class="flex flex-wrap items-center gap-1.5">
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
					<span class="ml-auto text-[11.5px] text-muted">{pollIntervalShown(shownInterval)}</span>
				</div>
				<p class="text-xs {interval.valid ? 'text-muted' : 'text-bad'}">{interval.note}</p>
				{#if intervalError}
					<div class="alert alert-error py-2 text-sm" role="alert"><span>{intervalError}</span></div>
				{:else if intervalSaved}
					<p class="text-xs text-ok" role="status">{intervalSaved}</p>
				{/if}
			</section>

			<section class="space-y-3 border-t border-line pt-4" aria-labelledby="bt-link-heading">
				<div class="flex items-center justify-between gap-4">
					<div class="min-w-0">
						<h3 id="bt-link-heading" class="text-sm font-semibold">Persistent Bluetooth link</h3>
						<p class="text-xs text-muted">Applies from the next lock session.</p>
					</div>
					<input
						type="checkbox"
						class="switch"
						aria-label="Persistent Bluetooth link"
						checked={persistentLink}
						disabled={persistentBusy}
						onchange={handlePersistentChange}
					/>
				</div>
				<div class="alert alert-warning py-2 text-xs" role="alert">
					<span>
						<strong>Battery drain:</strong> the radio stays connected continuously. The lock accepts
						only one Bluetooth connection, so the vendor phone app cannot connect as a backup while
						the board holds it.
					</span>
				</div>
				{#if persistentError}
					<div class="alert alert-error py-2 text-sm" role="alert"><span>{persistentError}</span></div>
				{:else if persistentSaved}
					<p class="text-xs text-ok" role="status">{persistentSaved}</p>
				{/if}
			</section>
		</div>
	</details>
{/if}
