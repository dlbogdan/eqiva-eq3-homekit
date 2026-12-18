<script lang="ts">
	import { resetPairings, saveConfig } from '$lib/services/api';
	import type { HKInfo, MiscConfig } from '$lib/types/api';
	import { diff } from '$lib/utils/objDiff';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import PairingQR from './PairingQR.svelte';
	import SaveBar from './SaveBar.svelte';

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

	const dirty = $derived(
		Boolean(misc) &&
			Object.keys(diff($state.snapshot(baseline), $state.snapshot(config))).length > 0
	);

	const colorOptions = [
		{ value: 0, label: 'Tan', style: 'background:#ddd5cc;color:#3E2723' },
		{ value: 1, label: 'Gold', style: 'background:#e6d1a8;color:#3E2723' },
		{ value: 2, label: 'Silver', style: 'background:#cecece;color:#212121' },
		{ value: 3, label: 'Black', style: 'background:#2a2a2a;color:#fff' }
	];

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
			}
		} catch (e) {
			notifications.addError(e instanceof Error ? e.message : String(e));
		}
	}

	function resetForm() {
		config = $state.snapshot(baseline);
	}

	let resettingHomeKit = $state(false);
	async function resetHomeKit() {
		if (resettingHomeKit) return;
		if (!confirm('This will reset the HomeKit pairings, please confirm.')) return;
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
		<div>
			<h1 class="page-title">Apple Home</h1>
			<p class="page-sub">HomeKit pairing, HomeKey behaviour, and the reader identity presented to Apple Home.</p>
		</div>
	</div>

	{#if !misc && error}
		<div class="alert alert-error"><span>Error: {error}</span></div>
	{:else if misc}
		<form onsubmit={saveConfigForm} class="space-y-4">
			<div class="panel panel-pad space-y-4">
				<div>
					<h2 class="panel-title">HomeKit pairing</h2>
					<p class="panel-sub">The accessory name, setup code, and pairing QR shared with Apple Home.</p>
				</div>

				<div class="grid gap-4 md:grid-cols-2">
					<div class="field">
						<label class="field-label" for="device-name">Device Name</label>
						<input
							id="device-name"
							type="text"
							bind:value={config.deviceName}
							placeholder="HomeKey-Lock"
							class="input"
							required
						/>
					</div>
					<div class="field">
						<label class="field-label" for="setup-code">Setup Code</label>
						<input
							id="setup-code"
							type="text"
							bind:value={config.setupCode}
							placeholder="111-11-111"
							maxlength="8"
							class="input font-mono tracking-wider"
							required
							inputmode="numeric"
						/>
					</div>
				</div>

				<PairingQR setupCode={config.setupCode} />
			</div>

			<div class="panel panel-pad space-y-4">
				<div>
					<h2 class="panel-title">HomeKey</h2>
					<p class="panel-sub">Behaviour and appearance of HomeKey taps in Apple Wallet.</p>
				</div>

				<div class="space-y-2">
					<label class="switch-row">
						<div>
							<p class="switch-row-title">Always Lock on HomeKey</p>
							<p class="switch-row-sub">Lock the device when HomeKey is tapped regardless of current state</p>
						</div>
						<input type="checkbox" class="switch" bind:checked={config.lockAlwaysLock} />
					</label>
					<label class="switch-row">
						<div>
							<p class="switch-row-title">Always Unlock on HomeKey</p>
							<p class="switch-row-sub">Unlock the device when HomeKey is tapped regardless of current state</p>
						</div>
						<input type="checkbox" class="switch" bind:checked={config.lockAlwaysUnlock} />
					</label>
					<label class="switch-row">
						<div>
							<p class="switch-row-title">SmartLock Battery Reporting</p>
							<p class="switch-row-sub">Enable battery level reporting from the physical lock (via MQTT) to HomeKit</p>
						</div>
						<input type="checkbox" class="switch" bind:checked={config.proxBatEnabled} />
					</label>
					<label class="switch-row">
						<div>
							<p class="switch-row-title">Auth Precompute Cache</p>
							<p class="switch-row-sub">Faster HomeKey authentication on chips w/o acceleration</p>
						</div>
						<input type="checkbox" class="switch" bind:checked={config.hkAuthPrecomputeEnabled} />
					</label>
				</div>

				<div class="field">
					<span class="field-label">HomeKey Finish Color</span>
					<div class="grid grid-cols-2 gap-2 sm:grid-cols-4">
						{#each colorOptions as color}
							<button
								type="button"
								class="btn justify-center border-transparent {config.hk_key_color === color.value ? 'ring-2 ring-primary ring-offset-2 ring-offset-base-200' : ''}"
								style={color.style}
								onclick={() => (config.hk_key_color = color.value)}
							>
								{color.label}
							</button>
						{/each}
					</div>
				</div>
			</div>

			<SaveBar {dirty} onReset={resetForm} note="Saving restarts the device to apply Apple Home settings." />
		</form>
	{/if}

	{#if hkInfo}
		<div class="panel panel-pad mt-4 space-y-4">
			<div>
				<h2 class="panel-title">Reader identity</h2>
				<p class="panel-sub">Identifiers and issuers published to Apple Home for HomeKey.</p>
			</div>
			<div class="grid gap-2 sm:grid-cols-3">
				<div class="subpanel">
					<div class="text-[11px] text-muted">Reader GID</div>
					<div class="mt-1 font-mono text-sm break-all">{hkInfo.group_identifier || 'N/A'}</div>
				</div>
				<div class="subpanel">
					<div class="text-[11px] text-muted">Reader ID</div>
					<div class="mt-1 font-mono text-sm break-all">{hkInfo.unique_identifier || 'N/A'}</div>
				</div>
				<div class="subpanel">
					<div class="text-[11px] text-muted">Issuers</div>
					<div class="mt-1 text-sm font-semibold">{hkInfo.issuers?.length || 0}</div>
				</div>
			</div>

			{#if hkInfo.issuers && hkInfo.issuers.length > 0}
				<div class="space-y-2">
					{#each hkInfo.issuers as issuer, index (`issuer-${index}`)}
						<details class="subpanel">
							<summary class="text-sm font-semibold">Issuer {index + 1}</summary>
							<div class="mt-3 space-y-2">
								<div>
									<div class="text-[11px] text-muted">Issuer ID</div>
									<div class="font-mono text-xs break-all">{issuer.issuerId || 'N/A'}</div>
								</div>
								{#if issuer.endpoints && issuer.endpoints.length > 0}
									<div>
										<div class="mb-1 text-[11px] text-muted">Endpoints</div>
										<ul class="space-y-1">
											{#each issuer.endpoints as endpoint, epIndex (`ep-${epIndex}`)}
												<li class="rounded-lg border border-line bg-base-200 px-3 py-1.5 font-mono text-xs">
													{endpoint.endpointId || 'N/A'}
												</li>
											{/each}
										</ul>
									</div>
								{/if}
							</div>
						</details>
					{/each}
				</div>
			{/if}
		</div>
	{:else if error && misc}
		<div class="alert alert-warning mt-4"><span>Reader identity unavailable: {error}</span></div>
	{/if}

	<div class="panel danger-panel panel-pad mt-4 flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
		<div>
			<h2 class="panel-title">Reset HomeKit</h2>
			<p class="panel-sub">Only un-pairs the board from Apple Home. The lock registration stays intact.</p>
		</div>
		<button type="button" class="btn btn-danger btn-sm shrink-0" disabled={resettingHomeKit} onclick={resetHomeKit}>
			{#if resettingHomeKit}
				<span class="loading-spinner loading-xs"></span>
			{/if}
			Reset HomeKit
		</button>
	</div>
</div>
