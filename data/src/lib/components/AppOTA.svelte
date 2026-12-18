<script lang="ts">
	import { onDestroy, onMount } from 'svelte';
	import ws, { type WebSocketEvent } from '$lib/services/ws.js';
	import type { ApiResponse, Either, OTAStatus } from '$lib/types/api';
	import { type WebSocketState } from '$lib/stores/websocket.svelte';
	import { systemInfo } from '$lib/stores/system.svelte';
	import { getChipModelString } from '$lib/utils/chipModel';
	import Icon from './Icon.svelte';

	let firmwareFile = $state<File | null>(null);
	let littlefsFile = $state<File | null>(null);
	let uploading = $state(false);
	let currentUploadType = $state('');
	let sequentialUpload = $state(false);
	let otaStatus = $state({
		in_progress: false,
		bytes_written: 0,
		total_bytes: 0,
		progress_percent: 0,
		error: '',
		current_version: '',
		compile_date: '',
		compile_time: '',
		running_partition: '',
		next_update_partition: '',
		upload_type: ''
	});
	const chipModel = $derived(systemInfo.chip_model || 0);

	let otaLogs = $state<{ type: string; message: string; timestamp: string }[]>([]);
	let firmwareInput = $state<HTMLInputElement | null>(null);
	let littlefsInput = $state<HTMLInputElement | null>(null);
	let lastLoggedPercent = $state(0);

	const progressPercent = $derived(otaStatus.progress_percent || 0);
	const currentBytes = $derived(otaStatus.bytes_written || 0);
	const totalBytes = $derived(otaStatus.total_bytes || getCurrentFileSize());

	function getCurrentFileSize() {
		if (currentUploadType === 'firmware' && firmwareFile) {
			return firmwareFile.size;
		} else if (currentUploadType === 'littlefs' && littlefsFile) {
			return littlefsFile.size;
		}
		return 0;
	}

	const isDisabled = $derived(otaStatus.in_progress || uploading);
	const canUploadFirmware = $derived(Boolean(firmwareFile && !isDisabled));
	const canUploadLittleFS = $derived(Boolean(littlefsFile && !isDisabled));
	const canUploadBoth = $derived(Boolean(firmwareFile && littlefsFile && !isDisabled));

	const currentUploadStep = $derived(
		otaStatus.upload_type === 'firmware'
			? 'Firmware'
			: otaStatus.upload_type === 'littlefs'
				? 'LittleFS'
				: 'Upload'
	);
	const uploadStepText = $derived(
		sequentialUpload
			? otaStatus.upload_type === 'firmware'
				? 'Step 1/2: Uploading Firmware...'
				: otaStatus.upload_type === 'littlefs'
					? 'Step 2/2: Uploading LittleFS...'
					: ''
			: ''
	);

	function formatBytes(bytes: number) {
		if (bytes === 0) return '0 Bytes';
		const k = 1024;
		const sizes = ['Bytes', 'KB', 'MB', 'GB'];
		const i = Math.floor(Math.log(bytes) / Math.log(k));
		return parseFloat((bytes / Math.pow(k, i)).toFixed(2)) + ' ' + sizes[i];
	}

	function addLog(type: string, message: string) {
		const timestamp = new Date().toLocaleString();
		otaLogs.unshift({ type, message, timestamp });
		if (otaLogs.length > 20) {
			otaLogs = otaLogs.slice(0, 20);
		}
	}

	function handleWebSocketMessage(evt: WebSocketEvent<Either<OTAStatus, WebSocketState>>) {
		if (evt.type === 'message' && evt.data.type === 'ota_status') {
			const previousStatus = { ...otaStatus };
			otaStatus = { ...otaStatus, ...evt.data };

			if (evt.data.error && evt.data.error !== previousStatus.error) {
				addLog('error', `OTA Error: ${evt.data.error}`);
			} else if (evt.data.in_progress && evt.data.progress_percent !== undefined) {
				const percent = Math.round(evt.data.progress_percent);
				if (percent > 0 && percent !== lastLoggedPercent && percent % 10 === 0) {
					addLog('info', `Upload progress: ${percent}%`);
					lastLoggedPercent = percent;
				}
			} else if (!evt.data.in_progress && previousStatus.in_progress) {
				lastLoggedPercent = 0;
			}
		} else if (evt.type == 'message' && evt.data.type == 'ota_info') {
			otaStatus = { ...otaStatus, ...evt.data };
		} else if (evt.type == 'status' && evt.data.state == 'open') {
			requestOTAInfo();
		}
	}

	function onFirmwareSelected(event: Event) {
		const file = (event.target as HTMLInputElement).files?.[0];
		if (!file) return;
		if (file.name.endsWith('.bin')) {
			firmwareFile = file;
			addLog('info', `Selected firmware: ${file.name} (${formatBytes(file.size)})`);
		} else {
			addLog('error', 'Please select a .bin firmware file');
			clearFirmwareInput();
		}
	}

	function onLittlefsSelected(event: Event) {
		const file = (event.target as HTMLInputElement).files?.[0];
		if (!file) return;
		if (file.name.endsWith('.bin')) {
			littlefsFile = file;
			addLog('info', `Selected LittleFS: ${file.name} (${formatBytes(file.size)})`);
		} else {
			addLog('error', 'Please select a .bin LittleFS file');
			clearLittlefsInput();
		}
	}

	function clearFirmwareInput() {
		if (firmwareInput) firmwareInput.value = '';
	}
	function clearLittlefsInput() {
		if (littlefsInput) littlefsInput.value = '';
	}
	function clearFirmwareFile() {
		firmwareFile = null;
		clearFirmwareInput();
		addLog('info', 'Firmware file cleared');
	}
	function clearLittlefsFile() {
		littlefsFile = null;
		clearLittlefsInput();
		addLog('info', 'LittleFS file cleared');
	}

	async function uploadFirmware(skipReboot = false) {
		if (!firmwareFile) {
			addLog('error', 'Please select a firmware file first');
			return false;
		}
		if (isDisabled) {
			addLog('error', 'Upload already in progress');
			return false;
		}
		uploading = true;
		currentUploadType = 'firmware';
		lastLoggedPercent = 0;
		addLog('info', `Starting firmware upload: ${firmwareFile.name}`);
		try {
			const url = `/ota/upload?skipReboot=${skipReboot}`;
			const response = await fetch(url, {
				method: 'POST',
				body: firmwareFile,
				headers: { 'Content-Type': 'application/octet-stream' }
			});
			const result: ApiResponse<undefined> = await response.json();
			if (result.success) {
				addLog('success', result.message || 'Firmware uploaded successfully');
				if (!skipReboot) clearFirmwareFile();
				return true;
			} else {
				addLog('error', result.error || 'Firmware upload failed');
				return false;
			}
		} catch (error) {
			addLog(
				'error',
				`Firmware upload failed: ${error instanceof Error ? error.message : String(error)}`
			);
			return false;
		} finally {
			if (!skipReboot) {
				uploading = false;
				currentUploadType = '';
			}
		}
	}

	async function uploadLittleFS(ignoreDisabled = false, skipReboot = true) {
		if (!littlefsFile) {
			addLog('error', 'Please select a LittleFS file first');
			return false;
		}
		if (isDisabled && !ignoreDisabled) {
			addLog('error', 'Upload already in progress');
			return false;
		}
		uploading = true;
		currentUploadType = 'littlefs';
		lastLoggedPercent = 0;
		addLog('info', `Starting LittleFS upload: ${littlefsFile.name}`);
		try {
			const response = await fetch(`/ota/littlefs?skipReboot=${skipReboot}`, {
				method: 'POST',
				body: littlefsFile,
				headers: { 'Content-Type': 'application/octet-stream' }
			});
			const result: ApiResponse<undefined> = await response.json();
			if (result.success) {
				addLog('success', result.message || 'LittleFS uploaded successfully');
				clearLittlefsFile();
				return true;
			} else {
				addLog('error', result.error || 'LittleFS upload failed');
				return false;
			}
		} catch (error) {
			addLog(
				'error',
				`LittleFS upload failed: ${error instanceof Error ? error.message : String(error)}`
			);
			return false;
		} finally {
			uploading = false;
			currentUploadType = '';
		}
	}

	async function uploadBoth() {
		if (!firmwareFile || !littlefsFile) {
			addLog('error', 'Please select both firmware and LittleFS files');
			return;
		}
		if (isDisabled) {
			addLog('error', 'Upload already in progress');
			return;
		}
		sequentialUpload = true;
		addLog('info', 'Starting sequential upload: firmware first, then LittleFS');
		try {
			const firmwareSuccess = await uploadFirmware(true);
			if (!firmwareSuccess) throw new Error('Firmware upload failed');
			await new Promise((resolve) => setTimeout(resolve, 1000));
			const littlefsSuccess = await uploadLittleFS(true, false);
			if (!littlefsSuccess) throw new Error('LittleFS upload failed');
			addLog('success', 'Both uploads completed successfully! Device will reboot now.');
			clearFirmwareFile();
			clearLittlefsFile();
		} catch (error) {
			addLog(
				'error',
				`Sequential upload failed: ${error instanceof Error ? error.message : String(error)}`
			);
		} finally {
			uploading = false;
			currentUploadType = '';
			sequentialUpload = false;
		}
	}

	function requestOTAInfo() {
		if (ws && ws.connected) {
			ws.send({ type: 'ota_info' });
		}
	}

	let wsUnsubscribe = $state<(() => void) | null>(null);

	onMount(() => {
		if (ws && typeof ws.on === 'function') {
			wsUnsubscribe = ws.on(handleWebSocketMessage);
		} else {
			addLog('error', 'WebSocket service not available');
		}
		requestOTAInfo();
	});

	onDestroy(() => {
		if (wsUnsubscribe && typeof wsUnsubscribe === 'function') {
			wsUnsubscribe();
		}
	});
</script>

<div class="page">
	<div class="page-head">
		<div>
			<h1 class="page-title">Updates</h1>
			<p class="page-sub">Update firmware and filesystem over-the-air.</p>
		</div>
	</div>

	<div class="space-y-4">
		<!-- Device Information -->
		<div class="panel panel-pad space-y-4">
			<div>
				<h2 class="panel-title">Device Information</h2>
				<p class="panel-sub">Current firmware and partition status</p>
			</div>
			<div class="grid gap-3 sm:grid-cols-2 lg:grid-cols-4">
				<div class="subpanel">
					<div class="mb-1 text-[11px] text-muted">Current Version</div>
					<div class="text-sm font-medium">{otaStatus.current_version || 'Unknown'}</div>
				</div>
				<div class="subpanel">
					<div class="mb-1 text-[11px] text-muted">Chip Model</div>
					<div class="text-sm font-medium">{getChipModelString(chipModel)}</div>
				</div>
				<div class="subpanel">
					<div class="mb-1 text-[11px] text-muted">Running Partition</div>
					<div class="text-sm font-medium">{otaStatus.running_partition || 'Unknown'}</div>
				</div>
				<div class="subpanel">
					<div class="mb-1 text-[11px] text-muted">Update Partition</div>
					<div class="text-sm font-medium">{otaStatus.next_update_partition || 'Unknown'}</div>
				</div>
			</div>
		</div>

		<!-- Upload Section -->
		<div class="grid gap-4 lg:grid-cols-2">
			<div class="panel panel-pad space-y-4">
				<div>
					<h2 class="panel-title">Firmware</h2>
					<p class="panel-sub">Upload compiled firmware binary</p>
				</div>
				<div class="field">
					<label class="field-label" for="firmware-input">Firmware File (.bin)</label>
					<input
						id="firmware-input"
						bind:this={firmwareInput}
						type="file"
						accept=".bin"
						onchange={onFirmwareSelected}
						disabled={isDisabled}
						class="input file:text-xs"
					/>
					<span class="field-help">Select compiled firmware binary (.bin)</span>
				</div>
				{#if firmwareFile}
					<div class="subpanel flex items-center justify-between gap-2">
						<div class="min-w-0">
							<div class="truncate text-sm font-medium">{firmwareFile.name}</div>
							<div class="text-xs text-muted">{formatBytes(firmwareFile.size)}</div>
						</div>
						<button
							type="button"
							onclick={clearFirmwareFile}
							disabled={isDisabled}
							class="btn btn-ghost btn-sm btn-square shrink-0"
							aria-label="Clear firmware file"
						>
							<Icon name="x" size={15} />
						</button>
					</div>
				{/if}
				<button
					type="button"
					onclick={() => uploadFirmware()}
					disabled={!canUploadFirmware}
					class="btn btn-sm btn-primary btn-block"
				>
					{#if uploading && currentUploadType === 'firmware'}
						<span class="loading-spinner loading-xs"></span>
					{:else}
						<Icon name="upload" size={15} />
					{/if}
					{uploading && currentUploadType === 'firmware' ? 'Uploading...' : 'Upload Firmware'}
				</button>
			</div>

			<div class="panel panel-pad space-y-4">
				<div>
					<h2 class="panel-title">Filesystem</h2>
					<p class="panel-sub">Upload filesystem binary</p>
				</div>
				<div class="field">
					<label class="field-label" for="littlefs-input">LittleFS File (.bin)</label>
					<input
						id="littlefs-input"
						bind:this={littlefsInput}
						type="file"
						accept=".bin"
						onchange={onLittlefsSelected}
						disabled={isDisabled}
						class="input file:text-xs"
					/>
					<span class="field-help">Select filesystem binary (.bin)</span>
				</div>
				{#if littlefsFile}
					<div class="subpanel flex items-center justify-between gap-2">
						<div class="min-w-0">
							<div class="truncate text-sm font-medium">{littlefsFile.name}</div>
							<div class="text-xs text-muted">{formatBytes(littlefsFile.size)}</div>
						</div>
						<button
							type="button"
							onclick={clearLittlefsFile}
							disabled={isDisabled}
							class="btn btn-ghost btn-sm btn-square shrink-0"
							aria-label="Clear LittleFS file"
						>
							<Icon name="x" size={15} />
						</button>
					</div>
				{/if}
				<button
					type="button"
					onclick={() => uploadLittleFS()}
					disabled={!canUploadLittleFS}
					class="btn btn-sm btn-primary btn-block"
				>
					{#if uploading && currentUploadType === 'littlefs'}
						<span class="loading-spinner loading-xs"></span>
					{:else}
						<Icon name="upload" size={15} />
					{/if}
					{uploading && currentUploadType === 'littlefs' ? 'Uploading...' : 'Upload LittleFS'}
				</button>
			</div>
		</div>

		<!-- Upload Both Button (Full Width) -->
		{#if firmwareFile && littlefsFile}
			<button type="button" onclick={uploadBoth} disabled={!canUploadBoth} class="btn btn-primary btn-block">
				{#if uploading && sequentialUpload}
					<span class="loading-spinner loading-xs"></span>
				{:else}
					<Icon name="upload" size={16} />
				{/if}
				{uploading && sequentialUpload ? uploadStepText : 'Upload Both'}
			</button>
		{/if}

		<!-- Progress Bar -->
		{#if isDisabled}
			<div class="panel panel-pad space-y-2">
				<div class="flex justify-between text-sm">
					<span class="font-medium">{currentUploadStep} Progress</span>
					<span>{Math.round(progressPercent)}%</span>
				</div>
				<progress class="h-2 w-full" value={progressPercent} max="100"></progress>
				<div class="text-center text-xs text-muted">
					{formatBytes(currentBytes)} / {formatBytes(totalBytes)}
				</div>
			</div>
		{/if}

		<!-- Error Alert -->
		{#if otaStatus.error}
			<div class="alert alert-error">
				<div>
					<h3 class="font-semibold">Upload Error</h3>
					<div class="text-xs">{otaStatus.error}</div>
				</div>
			</div>
		{/if}

		<!-- Upload Log -->
		<div class="panel panel-pad space-y-3">
			<h2 class="panel-title">Upload Log</h2>
			{#if otaLogs.length === 0}
				<div class="py-8 text-center text-sm text-muted">No log entries yet</div>
			{:else}
				<div class="max-h-60 space-y-2 overflow-y-auto">
					{#each otaLogs as log, i (i)}
						<div class="subpanel">
							<div class="flex items-start justify-between gap-2">
								<div class="min-w-0 flex-1">
									<div
										class="text-sm font-medium"
										class:text-ok={log.type === 'success'}
										class:text-bad={log.type === 'error'}
										class:text-info={log.type === 'info'}
									>
										{log.message}
									</div>
									<div class="mt-1 text-[11px] text-muted">{log.timestamp}</div>
								</div>
								<span
									class="badge shrink-0"
									class:badge-success={log.type === 'success'}
									class:badge-error={log.type === 'error'}
									class:badge-info={log.type === 'info'}
								>
									{log.type}
								</span>
							</div>
						</div>
					{/each}
				</div>
			{/if}
		</div>
	</div>
</div>
