<script lang="ts">
	import { onDestroy, onMount } from 'svelte';
	import ws, { type WebSocketEvent } from '$lib/services/ws.js';
	import type { ApiResponse, Either, OTAStatus } from '$lib/types/api';
	import { type WebSocketState } from '$lib/stores/websocket.svelte';
	import { systemInfo } from '$lib/stores/system.svelte';
	import { confirm } from '$lib/stores/confirm.svelte';
	import { getChipModelString } from '$lib/utils/chipModel';
	import Icon from './Icon.svelte';
	import UploadTarget from './UploadTarget.svelte';

	let firmwareFile = $state<File | null>(null);
	let littlefsFile = $state<File | null>(null);
	let firmwareError = $state('');
	let littlefsError = $state('');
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
	const currentVersion = $derived(otaStatus.current_version || systemInfo.version || 'Unknown');

	let otaLogs = $state<{ type: string; message: string; timestamp: string }[]>([]);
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
	const canUploadBoth = $derived(Boolean(firmwareFile && littlefsFile && !isDisabled));

	const activeUploadType = $derived(otaStatus.upload_type || currentUploadType);
	const currentUploadStep = $derived(
		activeUploadType === 'firmware'
			? 'Firmware'
			: activeUploadType === 'littlefs'
				? 'LittleFS'
				: 'Upload'
	);
	const uploadStepText = $derived(
		sequentialUpload
			? activeUploadType === 'firmware'
				? 'Step 1/2: Uploading Firmware...'
				: activeUploadType === 'littlefs'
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

	function selectFirmware(file: File): boolean {
		if (!file.name.toLowerCase().endsWith('.bin')) {
			firmwareError = 'Please select a .bin firmware file.';
			addLog('error', 'Please select a .bin firmware file');
			return false;
		}
		firmwareFile = file;
		firmwareError = '';
		addLog('info', `Selected firmware: ${file.name} (${formatBytes(file.size)})`);
		return true;
	}

	function selectLittlefs(file: File): boolean {
		if (!file.name.toLowerCase().endsWith('.bin')) {
			littlefsError = 'Please select a .bin filesystem image.';
			addLog('error', 'Please select a .bin LittleFS file');
			return false;
		}
		littlefsFile = file;
		littlefsError = '';
		addLog('info', `Selected LittleFS: ${file.name} (${formatBytes(file.size)})`);
		return true;
	}

	function clearFirmwareFile() {
		firmwareFile = null;
		firmwareError = '';
		addLog('info', 'Firmware file cleared');
	}

	function clearLittlefsFile() {
		littlefsFile = null;
		littlefsError = '';
		addLog('info', 'LittleFS file cleared');
	}

	async function uploadFirmware(skipReboot = false, ask = true) {
		if (!firmwareFile) {
			firmwareError = 'Please select a firmware file first.';
			addLog('error', 'Please select a firmware file first');
			return false;
		}
		if (isDisabled) {
			addLog('error', 'Upload already in progress');
			return false;
		}
		if (!skipReboot && ask) {
			const ok = await confirm({
				title: 'Upload firmware?',
				message: `Upload “${firmwareFile.name}” (${formatBytes(firmwareFile.size)})? The board restarts when the upload finishes.`,
				confirmLabel: 'Upload & restart',
				danger: true
			});
			if (!ok) return false;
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
				const message = result.error || 'Firmware upload failed';
				firmwareError = message;
				addLog('error', message);
				return false;
			}
		} catch (error) {
			const message = error instanceof Error ? error.message : String(error);
			firmwareError = `Firmware upload failed: ${message}`;
			addLog('error', firmwareError);
			return false;
		} finally {
			if (!skipReboot) {
				uploading = false;
				currentUploadType = '';
			}
		}
	}

	async function uploadLittleFS(ignoreDisabled = false, skipReboot = true, ask = true) {
		if (!littlefsFile) {
			littlefsError = 'Please select a LittleFS file first.';
			addLog('error', 'Please select a LittleFS file first');
			return false;
		}
		if (isDisabled && !ignoreDisabled) {
			addLog('error', 'Upload already in progress');
			return false;
		}
		if (!skipReboot && ask) {
			const ok = await confirm({
				title: 'Upload filesystem?',
				message: `Upload “${littlefsFile.name}” (${formatBytes(littlefsFile.size)})? The board restarts when the upload finishes.`,
				confirmLabel: 'Upload & restart',
				danger: true
			});
			if (!ok) return false;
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
				const message = result.error || 'LittleFS upload failed';
				littlefsError = message;
				addLog('error', message);
				return false;
			}
		} catch (error) {
			const message = error instanceof Error ? error.message : String(error);
			littlefsError = `LittleFS upload failed: ${message}`;
			addLog('error', littlefsError);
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
		const ok = await confirm({
			title: 'Upload both files?',
			message: `Upload “${firmwareFile.name}” and “${littlefsFile.name}”? The board restarts when done.`,
			confirmLabel: 'Upload both',
			danger: true
		});
		if (!ok) return;
		sequentialUpload = true;
		addLog('info', 'Starting sequential upload: firmware first, then LittleFS');
		try {
			const firmwareSuccess = await uploadFirmware(true, false);
			if (!firmwareSuccess) throw new Error('Firmware upload failed');
			await new Promise((resolve) => setTimeout(resolve, 1000));
			const littlefsSuccess = await uploadLittleFS(true, false, false);
			if (!littlefsSuccess) throw new Error('LittleFS upload failed');
			addLog('success', 'Both uploads completed successfully! Device will reboot now.');
			clearFirmwareFile();
			clearLittlefsFile();
		} catch (error) {
			const message = error instanceof Error ? error.message : String(error);
			addLog('error', `Sequential upload failed: ${message}`);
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
		<h1 class="page-title">Updates</h1>
	</div>

	<div class="space-y-4">
		<section class="panel panel-pad" aria-label="Device information">
			<div class="flex flex-wrap items-center gap-x-5 gap-y-2">
				<span class="text-sm">Firmware <strong class="ml-1 font-mono">{currentVersion}</strong></span>
				<span class="text-xs text-muted">{getChipModelString(chipModel)}</span>
				<details class="disclosure ml-auto border-t-0">
					<summary class="!min-h-0 !py-1 text-xs font-normal text-muted">Partitions</summary>
					<div class="disclosure-body flex flex-wrap gap-x-5 gap-y-1 text-xs">
						<span>
							<span class="text-muted">Running</span>
							<span class="ml-1 font-mono">{otaStatus.running_partition || 'Unknown'}</span>
						</span>
						<span>
							<span class="text-muted">Next</span>
							<span class="ml-1 font-mono">{otaStatus.next_update_partition || 'Unknown'}</span>
						</span>
					</div>
				</details>
			</div>
		</section>

		<div class="grid gap-4 lg:grid-cols-2">
			<UploadTarget
				name="firmware"
				title="Firmware"
				placeholder="Select firmware (.bin)"
				file={firmwareFile}
				error={firmwareError}
				disabled={isDisabled}
				uploading={uploading && currentUploadType === 'firmware'}
				idleLabel="Upload firmware"
				uploadClass={firmwareFile && littlefsFile ? 'btn-outline' : 'btn-primary'}
				onFile={selectFirmware}
				onClear={clearFirmwareFile}
				onUpload={() => uploadFirmware()}
			/>
			<UploadTarget
				name="littlefs"
				title="Filesystem"
				placeholder="Select LittleFS image (.bin)"
				file={littlefsFile}
				error={littlefsError}
				disabled={isDisabled}
				uploading={uploading && currentUploadType === 'littlefs'}
				idleLabel="Upload LittleFS"
				uploadClass={firmwareFile && littlefsFile ? 'btn-outline' : 'btn-primary'}
				onFile={selectLittlefs}
				onClear={clearLittlefsFile}
				onUpload={() => uploadLittleFS(false, false, true)}
			/>
		</div>

		{#if firmwareFile && littlefsFile}
			<button type="button" onclick={uploadBoth} disabled={!canUploadBoth} class="btn btn-primary btn-lg btn-block">
				{#if uploading && sequentialUpload}
					<span class="loading-spinner loading-xs"></span>
				{:else}
					<Icon name="upload" size={18} />
				{/if}
				{uploading && sequentialUpload ? uploadStepText : 'Upload both'}
			</button>
		{/if}

		{#if isDisabled}
			<div class="panel panel-pad space-y-2" role="status" aria-live="polite">
				<div class="flex justify-between text-sm">
					<span class="font-medium">{currentUploadStep} upload</span>
					<span class="font-mono">{Math.round(progressPercent)}%</span>
				</div>
				<progress class="h-2 w-full" value={progressPercent} max="100"></progress>
				<div class="text-xs text-muted">
					{formatBytes(currentBytes)} / {formatBytes(totalBytes)}
				</div>
			</div>
		{/if}

		{#if otaStatus.error}
			<div class="alert alert-error" role="alert">
				<div>
					<strong class="text-sm">Upload error</strong>
					<div class="text-xs">{otaStatus.error}</div>
				</div>
			</div>
		{/if}

		{#if otaLogs.length > 0}
			<details class="disclosure panel px-4">
				<summary>
					Upload log
					<span class="ml-auto text-xs font-normal text-muted">{otaLogs.length} entries</span>
				</summary>
				<div class="disclosure-body max-h-64 overflow-y-auto">
					{#each otaLogs as log, i (i)}
						<div class="flex items-start justify-between gap-3 border-t border-line py-2 text-xs first:border-t-0">
							<div class="min-w-0 flex-1">
								<div
									class="break-words"
									class:text-ok={log.type === 'success'}
									class:text-bad={log.type === 'error'}
									class:text-info={log.type === 'info'}
								>
									{log.message}
								</div>
								<div class="mt-0.5 text-[11px] text-muted">{log.timestamp}</div>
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
					{/each}
				</div>
			</details>
		{/if}
	</div>
</div>
