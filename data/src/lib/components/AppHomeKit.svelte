<script lang="ts">
	import { resetPairings, saveConfig } from '$lib/services/api';
	import { p } from 'sv-router/generated';
	import type { HKInfo, MiscConfig } from '$lib/types/api';
	import { diff } from '$lib/utils/objDiff';
	import { applyTapAction, tapActionFromConfig, type TapAction } from '$lib/utils/homekitTap';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { confirm } from '$lib/stores/confirm.svelte';
	import { setPageDirty } from '$lib/stores/dirtyGuard.svelte';
	import PairingQR from './PairingQR.svelte';
	import FinishPicker from './FinishPicker.svelte';
	import SaveBar from './SaveBar.svelte';
	import RouteError from './RouteError.svelte';

	let {
		misc = null,
		hkInfo = null,
		error = null
	}: {
		misc?: MiscConfig | null;
		hkInfo?: HKInfo | null;
		error?: string | null;
	} = $props();

	// svelte-ignore state_referenced_locally
	let baseline = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));
	// svelte-ignore state_referenced_locally
	let config = $state<MiscConfig>(misc ? $state.snapshot(misc) : ({} as MiscConfig));
	let editingCode = $state(false);

	const dirty = $derived(
		Boolean(misc) &&
			Object.keys(diff($state.snapshot(baseline), $state.snapshot(config))).length > 0
	);
	const tapAction = $derived(tapActionFromConfig(config));
	const codeApplied = $derived(config.setupCode === baseline.setupCode);

	const tapOptions: { value: TapAction; label: string }[] = [
		{ value: 'toggle', label: 'Toggle' },
		{ value: 'lock', label: 'Lock' },
		{ value: 'unlock', label: 'Unlock' }
	];

	$effect(() => {
		setPageDirty(dirty);
		return () => setPageDirty(false);
	});

	function chooseTapAction(action: TapAction) {
		Object.assign(config, applyTapAction(action));
	}

	async function saveConfigForm(e: Event) {
		e.preventDefault();
		if (!misc) return;
		const payload = diff($state.snapshot(baseline), $state.snapshot(config));
		if (Object.keys(payload).length === 0) return;
		try {
			const result = await saveConfig('misc', payload);
			if (result.success) {
				baseline = $state.snapshot(result.data);
				config = $state.snapshot(result.data);
				editingCode = false;
			}
		} catch (e) {
			notifications.addError(e instanceof Error ? e.message : String(e));
		}
	}

	function resetForm() {
		config = $state.snapshot(baseline);
		editingCode = false;
	}

	let resettingHomeKit = $state(false);
	async function resetHomeKit() {
		if (resettingHomeKit) return;
		const ok = await confirm({
			title: 'Reset HomeKit?',
			message: 'Un-pairs the board from Apple Home. The lock registration stays intact.',
			confirmLabel: 'Reset HomeKit',
			danger: true
		});
		if (!ok) return;
		resettingHomeKit = true;
		try {
			await resetPairings();
		} finally {
			resettingHomeKit = false;
		}
	}
</script>

<div class="page">
	<div class="page-head">
		<h1 class="page-title">Apple Home</h1>
	</div>

	{#if !misc && error}
		<RouteError {error} />
	{:else if misc}
		<form onsubmit={saveConfigForm} class="space-y-4">
			<section class="panel panel-pad space-y-4" aria-labelledby="pairing-heading">
				<div class="flex items-center justify-between gap-3">
					<h2 id="pairing-heading" class="min-w-0 truncate text-sm font-semibold">
						{config.deviceName || 'N/A'}
					</h2>
					<a class="link shrink-0 text-xs" href={p('/system')}>Settings → Network</a>
				</div>

				<PairingQR setupCode={config.setupCode} applied={codeApplied}>
					{#if !editingCode}
						<button type="button" class="btn btn-sm" onclick={() => (editingCode = true)}>
							Edit code
						</button>
					{/if}
				</PairingQR>

				{#if editingCode}
					<div class="field max-w-sm border-t border-line pt-4">
						<label class="field-label" for="setup-code">Setup code</label>
						<div class="flex gap-2">
							<input
								id="setup-code"
								type="text"
								bind:value={config.setupCode}
								placeholder="46637726"
								maxlength="8"
								class="input font-mono tracking-wider"
								required
								inputmode="numeric"
								pattern={'[0-9]{8}'}
								autocomplete="off"
								title="Exactly 8 digits"
							/>
							<button type="button" class="btn shrink-0" onclick={() => (editingCode = false)}>
								Done
							</button>
						</div>
						<span class="field-help">8 digits · shown as 466-37-726 in Apple Home</span>
					</div>
				{/if}
			</section>

			<section class="panel panel-pad space-y-4" aria-labelledby="homekey-heading">
				<h2 id="homekey-heading" class="panel-title">HomeKey</h2>

				<div class="border-t border-line pt-1">
					<label class="switch-row">
						<div>
							<p class="switch-row-title">Battery reporting</p>
							<p class="switch-row-sub">Report the physical lock battery to HomeKit via MQTT.</p>
						</div>
						<input type="checkbox" class="switch" bind:checked={config.proxBatEnabled} />
					</label>
				</div>

				<div class="flex flex-wrap items-center justify-between gap-3 border-t border-line pt-4">
					<span class="field-label" id="tap-action-label">On tap</span>
					<div class="tap-group" role="radiogroup" aria-labelledby="tap-action-label">
						{#each tapOptions as option (option.value)}
							<label class="tap-option">
								<input
									type="radio"
									name="hk-tap-action"
									value={option.value}
									checked={tapAction === option.value}
									onchange={() => chooseTapAction(option.value)}
								/>
								<span>{option.label}</span>
							</label>
						{/each}
					</div>
				</div>

				<div class="border-t border-line pt-4">
					<span class="field-label">Finish</span>
					<div class="mt-2.5">
						<FinishPicker bind:value={config.hk_key_color} />
					</div>
				</div>

				<details class="disclosure">
					<summary>Advanced</summary>
					<div class="disclosure-body">
						<label class="switch-row !border-0 !pt-0">
							<div>
								<p class="switch-row-title">Auth precompute cache</p>
								<p class="switch-row-sub">Faster HomeKey auth on chips without hardware acceleration.</p>
							</div>
							<input type="checkbox" class="switch" bind:checked={config.hkAuthPrecomputeEnabled} />
						</label>
					</div>
				</details>
			</section>

			<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply Apple Home settings." />
		</form>
	{/if}

	{#if hkInfo}
		<details class="disclosure panel mt-4 px-4">
			<summary>HomeKit details</summary>
			<div class="disclosure-body space-y-4">
				<div class="grid gap-x-8 sm:grid-cols-2">
					<div class="row first:border-t-0 sm:first:border-t">
						<span class="row-label">Reader GID</span>
						<span class="row-value break-all font-mono text-xs">{hkInfo.group_identifier || 'N/A'}</span>
					</div>
					<div class="row first:border-t-0 sm:first:border-t">
						<span class="row-label">Reader ID</span>
						<span class="row-value break-all font-mono text-xs">{hkInfo.unique_identifier || 'N/A'}</span>
					</div>
				</div>
				{#if hkInfo.issuers && hkInfo.issuers.length > 0}
					<div class="space-y-2">
						{#each hkInfo.issuers as issuer, index (`issuer-${index}`)}
							<details class="disclosure">
								<summary class="!min-h-0 !py-2">Issuer {index + 1}</summary>
								<div class="disclosure-body space-y-2">
									<div>
										<div class="text-xs text-muted">Issuer ID</div>
										<div class="break-all font-mono text-xs">{issuer.issuerId || 'N/A'}</div>
									</div>
									{#if issuer.endpoints && issuer.endpoints.length > 0}
										<div>
											<div class="mb-1 text-xs text-muted">Endpoints</div>
											<ul class="space-y-1">
												{#each issuer.endpoints as endpoint, epIndex (`ep-${epIndex}`)}
													<li class="break-all font-mono text-xs">{endpoint.endpointId || 'N/A'}</li>
												{/each}
											</ul>
										</div>
									{/if}
								</div>
							</details>
						{/each}
					</div>
				{/if}
				<div class="flex flex-wrap items-center justify-between gap-3 border-t border-line pt-4">
					<div class="min-w-0">
						<h3 class="text-sm font-semibold">Reset HomeKit</h3>
						<p class="text-xs text-muted">Un-pairs from Apple Home; lock registration stays intact.</p>
					</div>
					<button
						type="button"
						class="btn btn-danger btn-sm shrink-0"
						disabled={resettingHomeKit}
						onclick={resetHomeKit}
					>
						{#if resettingHomeKit}<span class="loading-spinner loading-xs"></span>{/if}
						Reset HomeKit
					</button>
				</div>
			</div>
		</details>
	{:else if error && misc}
		<div class="alert alert-warning mt-4" role="alert">
			<span class="min-w-0 flex-1">Reader identity unavailable: {error}</span>
			<button type="button" class="btn btn-sm shrink-0" onclick={() => location.reload()}>Retry</button>
		</div>
	{/if}
</div>
