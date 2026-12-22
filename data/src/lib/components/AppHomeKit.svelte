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
	const finishLabels = ['Tan', 'Gold', 'Silver', 'Black'];
	const finishLabel = $derived(finishLabels[config.hk_key_color] ?? 'Unknown');
	const controllers = $derived(hkInfo?.controllers ?? []);
	const controllerCount = $derived(controllers.length);
	const adminCount = $derived(controllers.filter((controller) => controller.admin).length);
	const paired = $derived(
		typeof hkInfo?.paired === 'boolean' ? hkInfo.paired : controllerCount > 0
	);
	const pairingStatusLabel = $derived(
		!hkInfo
			? 'Pairing state unavailable'
			: paired
				? `Paired with Apple Home · ${controllerCount} controller${controllerCount === 1 ? '' : 's'}${adminCount ? ` (${adminCount} admin)` : ''}`
				: 'Not paired with Apple Home'
	);

	const tapOptions: { value: TapAction; label: string }[] = [
		{ value: 'toggle', label: 'Toggle' },
		{ value: 'lock', label: 'Lock' },
		{ value: 'unlock', label: 'Unlock' }
	];
	const tapLabel = $derived(
		tapOptions.find((option) => option.value === tapAction)?.label ?? tapAction
	);

	function displayControllerId(id: string): string {
		if (!/^[0-9A-Fa-f]{72}$/.test(id)) return id;
		let decoded = '';
		for (let i = 0; i < id.length; i += 2) {
			const code = Number.parseInt(id.slice(i, i + 2), 16);
			if (code < 0x20 || code > 0x7e) return id;
			decoded += String.fromCharCode(code);
		}
		return decoded;
	}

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
			title: 'Reset Apple Home pairing?',
			message:
				'Un-pairs the board from Apple Home and removes all paired controllers. The lock registration stays intact.',
			confirmLabel: 'Reset Apple Home pairing',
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
				<div class="flex items-start justify-between gap-3">
					<div class="min-w-0">
						<h2 id="pairing-heading" class="min-w-0 truncate text-sm font-semibold">
							{config.deviceName || 'N/A'}
						</h2>
						<p class="mt-0.5 text-xs text-muted">Apple Home pairing</p>
					</div>
					<div class="flex shrink-0 items-center gap-2">
						<span class="badge {paired ? 'badge-success' : ''}">
							{paired ? 'Paired' : 'Not paired'}
						</span>
						<a class="link text-xs" href={p('/system')}>Settings → Network</a>
					</div>
				</div>

				<div>
					<div class="row">
						<span class="row-label">Pairing status</span>
						<span class="row-value">{pairingStatusLabel}</span>
					</div>
					<div class="row">
						<span class="row-label">HomeKey card</span>
						<span class="row-value">{finishLabel} key card</span>
					</div>
					<div class="row">
						<span class="row-label">On tap</span>
						<span class="row-value">{tapLabel}</span>
					</div>
					<div class="row">
						<span class="row-label">Battery reporting</span>
						<span class="row-value">{config.proxBatEnabled ? 'On' : 'Off'}</span>
					</div>
					<div class="row">
						<span class="row-label">Auth precompute cache</span>
						<span class="row-value">{config.hkAuthPrecomputeEnabled ? 'On' : 'Off'}</span>
					</div>
				</div>

				{#if !paired}
					<div class="border-t border-line pt-4">
						<h3 class="text-sm font-semibold">Pair this board</h3>
						<p class="mt-1 text-xs text-muted">
							Scan this code in Apple Home → Add Accessory. The code and QR are only needed while the board is not paired.
						</p>
						<div class="mt-4">
							<PairingQR setupCode={config.setupCode} applied={codeApplied}>
								{#if !editingCode}
									<button type="button" class="btn btn-sm" onclick={() => (editingCode = true)}>
										Edit code
									</button>
								{/if}
							</PairingQR>
						</div>
						{#if editingCode}
							<div class="field mt-4 max-w-sm border-t border-line pt-4">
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
					</div>
				{:else}
					<div class="flex flex-wrap items-center justify-between gap-3 border-t border-line pt-4">
						<div class="min-w-0">
							<h3 class="text-sm font-semibold">Reset Apple Home pairing</h3>
							<p class="text-xs text-muted">
								Removes all paired Apple Home controllers; lock registration stays intact. The setup code and QR return after reboot.
							</p>
						</div>
						<button
							type="button"
							class="btn btn-danger btn-sm shrink-0"
							disabled={resettingHomeKit}
							onclick={resetHomeKit}
						>
							{#if resettingHomeKit}<span class="loading-spinner loading-xs"></span>{/if}
							Reset Apple Home pairing
						</button>
					</div>
				{/if}
			</section>

			<section class="panel panel-pad space-y-4" aria-labelledby="homekey-heading">
				<h2 id="homekey-heading" class="panel-title">HomeKey settings</h2>

				<div class="border-t border-line pt-1">
					<label class="switch-row">
						<div>
							<p class="switch-row-title">Battery reporting</p>
							<p class="switch-row-sub">Show the lock's low-battery warning in Apple Home and lower its battery level while low.</p>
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
			<summary>Pairing diagnostics</summary>
			<div class="disclosure-body space-y-4">
				<div class="grid gap-x-8 sm:grid-cols-2">
					<div class="row first:border-t-0 sm:first:border-t">
						<span class="row-label">Pairing state</span>
						<span class="row-value">{paired ? 'Paired' : 'Not paired'}</span>
					</div>
					<div class="row first:border-t-0 sm:first:border-t">
						<span class="row-label">Controllers</span>
						<span class="row-value">{controllerCount} ({adminCount} admin)</span>
					</div>
					<div class="row first:border-t-0 sm:first:border-t">
						<span class="row-label">Reader GID</span>
						<span class="row-value break-all font-mono text-xs">{hkInfo.group_identifier || 'N/A'}</span>
					</div>
					<div class="row first:border-t-0 sm:first:border-t">
						<span class="row-label">Reader ID</span>
						<span class="row-value break-all font-mono text-xs">{hkInfo.unique_identifier || 'N/A'}</span>
					</div>
				</div>

				{#if hkInfo.controllers && hkInfo.controllers.length > 0}
					<div class="space-y-2 border-t border-line pt-3">
						<h3 class="text-sm font-semibold">Paired controllers</h3>
						{#each hkInfo.controllers as controller, index (`controller-${index}`)}
							<div class="rounded-md border border-line px-3 py-2">
								<div class="flex items-center justify-between gap-2">
									<span class="text-xs font-semibold">Controller {index + 1}</span>
									<span class="badge badge-sm">{controller.admin ? 'Admin' : 'Regular'}</span>
								</div>
								<div class="mt-1 break-all font-mono text-[11px] text-muted">
									{displayControllerId(controller.id) || 'N/A'}
								</div>
							</div>
						{/each}
					</div>
				{/if}

				{#if hkInfo.issuers && hkInfo.issuers.length > 0}
					<div class="space-y-2 border-t border-line pt-3">
						<h3 class="text-sm font-semibold">HomeKey issuers</h3>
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

				<p class="border-t border-line pt-3 text-xs text-muted">
					{#if paired}
						Apple Home does not expose the Apple ID or account email to the accessory. This board is paired with the controller IDs above; use Reset Apple Home pairing before pairing it with a different home.
					{:else}
						The setup code and QR are shown above because this board is not paired. Apple Home does not expose the Apple ID or account email to the accessory.
					{/if}
				</p>
			</div>
		</details>
	{:else if error && misc}
		<div class="alert alert-warning mt-4" role="alert">
			<span class="min-w-0 flex-1">Pairing diagnostics unavailable: {error}</span>
			<button type="button" class="btn btn-sm shrink-0" onclick={() => location.reload()}>Retry</button>
		</div>
	{/if}
</div>
