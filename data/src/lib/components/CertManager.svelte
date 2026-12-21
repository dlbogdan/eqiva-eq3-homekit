<script lang="ts">
	import type { CertificatesStatus } from '$lib/types/api';
	import { CertificateType } from '$lib/types/api';
	import { deleteCertificate, getCertificateStatus, uploadCertificate } from '$lib/services/api';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { confirm } from '$lib/stores/confirm.svelte';
	import { SvelteDate } from 'svelte/reactivity';
	import { onMount } from 'svelte';

	interface Props {
		/** Certificate type for the main certificate */
		certType: CertificateType;
		/** Certificate type for the private key */
		keyType: CertificateType;
		/** Certificate type for the CA certificate (optional) */
		caType?: CertificateType;
		/** Mode determines certificate requirements - mqtt (CA required) or https (cert+key required) */
		mode?: 'mqtt' | 'https';
	}

	let { certType, keyType, caType, mode = 'https' }: Props = $props();

	const certLabel = $derived(mode === 'mqtt' ? 'Client Certificate' : 'Certificate File');
	const keyLabel = $derived(mode === 'mqtt' ? 'Client Private Key' : 'Private Key');
	const caLabel = $derived(
		mode === 'mqtt' ? 'CA Certificate (Required)' : 'CA Certificate File (Optional)'
	);

	let selectedCertFile: File | null = $state(null);
	let selectedKeyFile: File | null = $state(null);
	let selectedCaFile: File | null = $state(null);
	let isUploading = $state(false);
	let deleting = $state<'' | 'cert' | 'ca'>('');
	let statusLoading = $state(true);
	let certInputRef: HTMLInputElement | null = $state(null);
	let keyInputRef: HTMLInputElement | null = $state(null);
	let caInputRef: HTMLInputElement | null = $state(null);

	let certStatus = $state<CertificatesStatus>();
	const hasCustomCert = $derived(certStatus?.[certType as keyof CertificatesStatus]);
	const certInfo = $derived(certStatus?.[certType as keyof CertificatesStatus] as any);
	const caCertInfo = $derived(certStatus?.[caType as keyof CertificatesStatus] as any);
	const isKeyMatch = $derived(
		(certStatus?.[certType as keyof CertificatesStatus] as any)?.keyMatchesCert ?? false
	);
	const keyInfo = $derived(certStatus?.[keyType as keyof CertificatesStatus] as any);

	const fetchCertificateStatus = async () => {
		statusLoading = true;
		try {
			const response = await getCertificateStatus();
			if (response.success && response.data) {
				certStatus = response.data;
			}
		} catch (e) {
			console.error('Error fetching certificate status:', e);
		} finally {
			statusLoading = false;
		}
	};
	onMount(() => {
		fetchCertificateStatus();
	});

	const isExpired = $derived.by(() => {
		if (!certInfo?.expiration?.to) return false;
		return new Date(certInfo.expiration.to) < new Date();
	});
	const isExpiringSoon = $derived.by(() => {
		if (!certInfo?.expiration?.to) return false;
		const expiryDate = new Date(certInfo.expiration.to);
		const thirtyDaysFromNow = new SvelteDate();
		thirtyDaysFromNow.setDate(thirtyDaysFromNow.getDate() + 30);
		return expiryDate <= thirtyDaysFromNow && expiryDate > new Date();
	});
	const isCaExpired = $derived.by(() => {
		if (!caCertInfo?.expiration?.to) return false;
		return new Date(caCertInfo.expiration.to) < new Date();
	});
	const isCaExpiringSoon = $derived.by(() => {
		if (!caCertInfo?.expiration?.to) return false;
		const expiryDate = new Date(caCertInfo.expiration.to);
		const thirtyDaysFromNow = new SvelteDate();
		thirtyDaysFromNow.setDate(thirtyDaysFromNow.getDate() + 30);
		return expiryDate <= thirtyDaysFromNow && expiryDate > new Date();
	});

	const VALID_CERT_EXTENSIONS = ['.pem', '.crt', '.cer'];
	const VALID_KEY_EXTENSIONS = ['.pem', '.key'];

	function isValidCertFile(file: File): boolean {
		const ext = '.' + file.name.split('.').pop()?.toLowerCase();
		return VALID_CERT_EXTENSIONS.includes(ext);
	}
	function isValidKeyFile(file: File): boolean {
		const ext = '.' + file.name.split('.').pop()?.toLowerCase();
		return VALID_KEY_EXTENSIONS.includes(ext);
	}
	function isValidCaFile(file: File): boolean {
		const ext = '.' + file.name.split('.').pop()?.toLowerCase();
		return VALID_CERT_EXTENSIONS.includes(ext);
	}

	function handleCertFileChange(event: Event) {
		const input = event.target as HTMLInputElement;
		const file = input.files?.[0];
		if (file && !isValidCertFile(file)) {
			notifications.addWarning('Please select a valid certificate file (.pem, .crt, .cer)');
			input.value = '';
			selectedCertFile = null;
			return;
		}
		selectedCertFile = file || null;
	}
	function handleKeyFileChange(event: Event) {
		const input = event.target as HTMLInputElement;
		const file = input.files?.[0];
		if (file && !isValidKeyFile(file)) {
			notifications.addWarning('Please select a valid private key file (.pem, .key)');
			input.value = '';
			selectedKeyFile = null;
			return;
		}
		selectedKeyFile = file || null;
	}
	function handleCaFileChange(event: Event) {
		const input = event.target as HTMLInputElement;
		const file = input.files?.[0];
		if (file && !isValidCaFile(file)) {
			notifications.addWarning('Please select a valid CA certificate file (.pem, .crt, .cer)');
			input.value = '';
			selectedCaFile = null;
			return;
		}
		selectedCaFile = file || null;
	}

	let uploadProgress = $state<{ [key: string]: number }>({ cert: 0, key: 0, ca: 0 });

	async function handleUpload() {
		if (mode === 'mqtt' && !selectedCaFile) {
			notifications.addError('Please select a CA certificate file for server verification');
			return;
		}
		if (selectedCertFile && !selectedKeyFile) {
			notifications.addError('Please select the private key that matches this certificate');
			return;
		}
		if (selectedKeyFile && !selectedCertFile) {
			notifications.addError('Please select the certificate that matches this private key');
			return;
		}

		isUploading = true;
		uploadProgress.cert = selectedCertFile ? 10 : 0;
		uploadProgress.key = selectedKeyFile ? 10 : 0;
		uploadProgress.ca = selectedCaFile ? 10 : 0;

		try {
			let certResult = { success: true };
			let keyResult = { success: true };
			let caResult = { success: true };

			if (selectedCaFile && caType !== undefined) {
				uploadProgress.ca = 50;
				const caContent = await selectedCaFile.text();
				caResult = await uploadCertificate(caType, caContent);
				uploadProgress.ca = 90;
			}
			if (selectedCertFile) {
				uploadProgress.cert = 50;
				const certContent = await selectedCertFile.text();
				certResult = await uploadCertificate(certType, certContent);
				uploadProgress.cert = 90;
			}
			if (selectedKeyFile) {
				uploadProgress.key = 50;
				const keyContent = await selectedKeyFile.text();
				keyResult = await uploadCertificate(keyType, keyContent);
				uploadProgress.key = 90;
			}

			if (certResult.success && keyResult.success && caResult.success) {
				uploadProgress.cert = selectedCertFile ? 100 : 0;
				uploadProgress.key = selectedKeyFile ? 100 : 0;
				uploadProgress.ca = selectedCaFile && caType !== undefined ? 100 : 0;

				selectedCertFile = null;
				selectedKeyFile = null;
				selectedCaFile = null;
				if (certInputRef) certInputRef.value = '';
				if (keyInputRef) keyInputRef.value = '';
				if (caInputRef) caInputRef.value = '';

				await fetchCertificateStatus();

				setTimeout(() => {
					uploadProgress = { cert: 0, key: 0, ca: 0 };
				}, 1000);
			}
		} catch (error) {
			const message = error instanceof Error ? error.message : String(error);
			notifications.addError(`Upload failed: ${message}`);
		} finally {
			isUploading = false;
		}
	}

	async function handleDelete(type: 'cert' | 'ca') {
		if (deleting) return;
		const ok = await confirm({
			title: type === 'cert' ? 'Delete certificate and key?' : 'Delete CA certificate?',
			message:
				type === 'cert'
					? `Removes the ${mode === 'https' ? 'server' : 'client'} certificate and private key.`
					: 'Removes the CA certificate.',
			confirmLabel: 'Delete',
			danger: true
		});
		if (!ok) return;

		deleting = type;
		try {
			if (type === 'cert') {
				const certResult = await deleteCertificate(certType);
				if (!certResult.success) {
					notifications.addError(certResult.error);
					return;
				}
				const keyResult = await deleteCertificate(keyType);
				if (!keyResult.success) {
					notifications.addError(keyResult.error);
					return;
				}
			} else if (caType !== undefined) {
				const caResult = await deleteCertificate(caType);
				if (!caResult.success) {
					notifications.addError(caResult.error);
					return;
				}
			}

			notifications.addSuccess(
				type === 'cert' ? 'Certificate and private key deleted.' : 'CA certificate deleted.'
			);
			await fetchCertificateStatus();
		} catch (error) {
			const message = error instanceof Error ? error.message : String(error);
			notifications.addError(`Delete failed: ${message}`);
		} finally {
			deleting = '';
		}
	}

	function formatDate(dateStr: string): string {
		try {
			return new Date(dateStr).toLocaleDateString();
		} catch {
			return dateStr;
		}
	}
</script>

<div class="space-y-3">
	<!-- Certificate Status Display -->
	<div class="space-y-3 border-t border-line pt-4" aria-live="polite">
		{#if statusLoading && !certStatus}
			<p class="flex items-center gap-2 text-xs text-muted" role="status">
				<span class="loading-spinner loading-xs"></span>
				Loading certificate status…
			</p>
		{:else if certInfo}
			<div class="space-y-2">
				<div class="flex items-center justify-between gap-2">
					<div class="flex items-center gap-2">
						<span class="text-sm font-semibold text-info">
							{mode === 'https' ? 'Server' : 'Client'} Certificate Present
						</span>
					</div>
					<button
						type="button"
						class="btn btn-sm btn-danger"
						disabled={deleting !== '' || isUploading}
						onclick={() => handleDelete('cert')}
					>
						{#if deleting === 'cert'}
							<span class="loading-spinner loading-xs"></span>
						{/if}
						{deleting === 'cert' ? 'Deleting…' : mode === 'https' ? 'Delete certificate & key' : 'Delete client cert & key'}
					</button>
				</div>
				<div class="space-y-1.5 text-[11.5px]">
					{#if certInfo.issuer}
						<div>
							<div class="text-muted">Issuer</div>
							<div class="font-mono truncate" title={certInfo.issuer}>{certInfo.issuer}</div>
						</div>
					{/if}
					{#if certInfo.subject}
						<div>
							<div class="text-muted">Subject</div>
							<div class="font-mono wrap-anywhere" title={certInfo.subject}>{certInfo.subject}</div>
						</div>
					{/if}
					{#if certInfo.serial}
						<div>
							<div class="text-muted">Serial number</div>
							<div class="font-mono wrap-anywhere" title={certInfo.serial}>{certInfo.serial}</div>
						</div>
					{/if}
					{#if certInfo.fingerprint}
						<div>
							<div class="text-muted">SHA1 Fingerprint</div>
							<div class="font-mono wrap-anywhere" title={certInfo.fingerprint}>{certInfo.fingerprint}</div>
						</div>
					{/if}
					{#if certInfo.expiration?.from && certInfo.expiration?.to}
						<div>
							<div class="text-muted">Valid Period</div>
							<div class="font-mono">
								{formatDate(certInfo.expiration.from)} - {formatDate(certInfo.expiration.to)}
							</div>
						</div>
					{/if}
					{#if keyInfo?.keyType}
						<div>
							<div class="text-muted">Key Type</div>
							<div class="font-mono truncate">{keyInfo.keyType}</div>
							{#if keyInfo.keyType === 'RSA'}
								<div class="alert alert-warning mt-2" role="status">
									<div>
										<p class="text-xs font-semibold">Switch to EC if possible</p>
										<p class="text-[11.5px] text-muted">
											RSA is computationally intensive and significantly slows down requests processing times
										</p>
									</div>
								</div>
							{/if}
						</div>
					{/if}
					<div class="flex items-center gap-2">
						{#if isKeyMatch}
							<span class="text-ok">Private key matches certificate</span>
						{:else if hasCustomCert}
							<span class="text-bad">Private key does not match certificate</span>
						{/if}
					</div>
				</div>
			</div>
		{:else}
			<p class="text-xs text-muted">No certificate uploaded yet.</p>
		{/if}

		{#if caCertInfo}
			<div class="border-t border-line pt-3">
				<div class="flex items-center justify-between gap-2">
					<div class="text-sm font-semibold text-info">CA Certificate Present</div>
					<button
						type="button"
						class="btn btn-sm btn-danger"
						disabled={deleting !== '' || isUploading}
						onclick={() => handleDelete('ca')}
					>
						{#if deleting === 'ca'}
							<span class="loading-spinner loading-xs"></span>
						{/if}
						{deleting === 'ca' ? 'Deleting…' : 'Delete CA certificate'}
					</button>
				</div>
				<div class="mt-2 space-y-1.5 text-[11.5px]">
					{#if caCertInfo.issuer}
						<div>
							<div class="text-muted">Issuer</div>
							<div class="font-mono wrap-anywhere" title={caCertInfo.issuer}>{caCertInfo.issuer}</div>
						</div>
					{/if}
					{#if caCertInfo.subject}
						<div>
							<div class="text-muted">Subject</div>
							<div class="font-mono wrap-anywhere" title={caCertInfo.subject}>{caCertInfo.subject}</div>
						</div>
					{/if}
					{#if caCertInfo.serial}
						<div>
							<div class="text-muted">Serial number</div>
							<div class="font-mono wrap-anywhere" title={caCertInfo.serial}>{caCertInfo.serial}</div>
						</div>
					{/if}
					{#if caCertInfo.fingerprint}
						<div>
							<div class="text-muted">SHA256 Fingerprint</div>
							<div class="font-mono wrap-anywhere" title={caCertInfo.fingerprint}>{caCertInfo.fingerprint}</div>
						</div>
					{/if}
					{#if caCertInfo.expiration?.from && caCertInfo.expiration?.to}
						<div>
							<div class="text-muted">Valid Period</div>
							<div class="font-mono">
								{formatDate(caCertInfo.expiration.from)} - {formatDate(caCertInfo.expiration.to)}
							</div>
						</div>
					{/if}
				</div>
			</div>
		{/if}
	</div>

	<!-- Warning Messages -->
	{#if isExpired}
		<div class="alert alert-error text-xs" role="alert">Certificate has expired. Upload a new certificate.</div>
	{:else if isExpiringSoon}
		<div class="alert alert-warning text-xs" role="status">Certificate expires within 30 days. Consider renewing it.</div>
	{/if}
	{#if isCaExpired}
		<div class="alert alert-error text-xs" role="alert">CA certificate has expired. Upload a new CA certificate.</div>
	{:else if isCaExpiringSoon}
		<div class="alert alert-warning text-xs" role="status">CA certificate expires within 30 days. Consider renewing it.</div>
	{/if}

	<!-- File Upload Section -->
	<div class="space-y-3 border-t border-line pt-4">
		<h3 class="text-sm font-semibold">Upload certificate</h3>
		<details class="disclosure">
			<summary class="!min-h-0 !py-2 text-xs">Certificate requirements</summary>
			<div class="disclosure-body">
				<ul class="list-inside list-disc space-y-0.5 text-xs text-muted">
					<li>PEM format</li>
					<li>RSA (2048+ bits) or SECP256R1 (P-256)</li>
					{#if mode === 'mqtt'}
						<li><strong>CA certificate</strong> verifies the MQTT broker</li>
						<li><strong>Client certificate + key</strong> only for mutual TLS (mTLS)</li>
					{:else}
						<li><strong>Server certificate + private key</strong> are required for HTTPS</li>
						<li><strong>CA certificate</strong> only for client certificate validation (mTLS)</li>
					{/if}
				</ul>
			</div>
		</details>

		<div class="grid gap-3 md:grid-cols-2">
			<div class="field">
				<label class="field-label" for="cert-file-input">
					{certLabel} (.pem, .crt, .cer){mode === 'mqtt' ? ' - Optional' : ''}
				</label>
				<div class="flex gap-2">
					<input
						id="cert-file-input"
						type="file"
						accept={VALID_CERT_EXTENSIONS.join(',')}
						onchange={handleCertFileChange}
						bind:this={certInputRef}
						class="input file:text-xs"
						disabled={isUploading}
					/>
					{#if selectedCertFile}
						<button
							type="button"
							class="btn btn-sm shrink-0"
							disabled={isUploading}
							onclick={() => {
								selectedCertFile = null;
								certInputRef!.value = '';
							}}>Remove</button
						>
					{/if}
				</div>
				{#if uploadProgress.cert > 0}
					<progress class="h-1.5 w-full" value={uploadProgress.cert} max="100" aria-label="Certificate upload progress"></progress>
				{/if}
			</div>

			<div class="field">
				<label class="field-label" for="key-file-input">
					{keyLabel} (.pem, .key){mode === 'mqtt' ? ' - Optional' : ''}
				</label>
				<div class="flex gap-2">
					<input
						id="key-file-input"
						type="file"
						accept={VALID_KEY_EXTENSIONS.join(',')}
						onchange={handleKeyFileChange}
						bind:this={keyInputRef}
						class="input file:text-xs"
						disabled={isUploading}
					/>
					{#if selectedKeyFile}
						<button
							type="button"
							class="btn btn-sm shrink-0"
							disabled={isUploading}
							onclick={() => {
								selectedKeyFile = null;
								keyInputRef!.value = '';
							}}>Remove</button
						>
					{/if}
				</div>
				{#if uploadProgress.key > 0}
					<progress class="h-1.5 w-full" value={uploadProgress.key} max="100" aria-label="Private key upload progress"></progress>
				{/if}
			</div>
		</div>

		<div class="field">
			<label class="field-label" for="ca-file-input">{caLabel} (.pem, .crt, .cer)</label>
			<div class="flex gap-2">
				<input
					id="ca-file-input"
					type="file"
					accept={VALID_CERT_EXTENSIONS.join(',')}
					onchange={handleCaFileChange}
					bind:this={caInputRef}
					class="input file:text-xs"
					disabled={isUploading}
				/>
				{#if selectedCaFile}
					<button
						type="button"
						class="btn btn-sm shrink-0"
						disabled={isUploading}
						onclick={() => {
							selectedCaFile = null;
							caInputRef!.value = '';
						}}>Remove</button
					>
				{/if}
			</div>
			{#if uploadProgress.ca > 0}
				<progress class="h-1.5 w-full" value={uploadProgress.ca} max="100" aria-label="CA certificate upload progress"></progress>
			{/if}
		</div>

		<button
			type="button"
			class="btn btn-sm btn-primary"
			disabled={isUploading ||
				(mode === 'mqtt' ? !selectedCaFile : !(selectedCertFile || selectedKeyFile || selectedCaFile))}
			onclick={handleUpload}
		>
			{#if isUploading}
				<span class="loading-spinner loading-xs"></span>
				Uploading…
			{:else}
				Upload
			{/if}
		</button>
	</div>
</div>
