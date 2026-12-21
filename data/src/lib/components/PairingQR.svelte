<script lang="ts">
	import type { Snippet } from 'svelte';
	import { qrSvg } from '$lib/utils/qr';

	interface Props {
		/** 8-digit HomeKit setup code, e.g. "46637726". */
		setupCode: string;
		/** 4-character Setup ID. HomeSpan's default is "HSPN" unless setQRID() is called. */
		setupId?: string;
		/** HAP accessory category. HomeKey-ESP32 registers as Category::Locks = 6. */
		category?: number;
		/** False while the form holds a code the board has not accepted yet. */
		applied?: boolean;
		children?: Snippet;
	}

	let { setupCode, setupId = 'HSPN', category = 6, applied = true, children }: Props = $props();

	// HAP setup payload: 9-byte value base36-encoded, prefixed with X-HM://.
	// BigInt is required because the payload exceeds 32 bits.
	const payloadUri = $derived.by(() => {
		const digits = (setupCode ?? '').replace(/\D/g, '');
		if (digits.length !== 8) return null;

		const code = BigInt(digits);
		const value = (BigInt(category) << 31n) | (2n << 27n) | code;

		let encoded = '';
		let n = value;
		const alphabet = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ';
		while (n > 0n) {
			encoded = alphabet[Number(n % 36n)] + encoded;
			n = n / 36n;
		}
		encoded = encoded.padStart(9, '0');

		return `X-HM://${encoded}${setupId.toUpperCase()}`;
	});

	const svg = $derived(payloadUri ? qrSvg(payloadUri) : null);

	const formattedCode = $derived.by(() => {
		const d = (setupCode ?? '').replace(/\D/g, '');
		return d.length === 8 ? `${d.slice(0, 3)}-${d.slice(3, 5)}-${d.slice(5)}` : setupCode;
	});
</script>

<div class="flex flex-col items-center gap-4 sm:flex-row sm:items-center sm:gap-5">
	<!-- White backing: scanners need a light quiet zone even in dark themes. -->
	<div class="flex size-36 shrink-0 items-center justify-center rounded-lg bg-white p-2">
		{#if svg}
			<div class="h-full w-full [&>svg]:h-full [&>svg]:w-full">{@html svg}</div>
		{:else}
			<span class="px-2 text-center text-xs text-[#475569]">Set an 8-digit code to generate the QR.</span>
		{/if}
	</div>
	<div class="min-w-0 flex-1 text-center sm:text-left">
		{#if svg}
			<p class="font-mono text-3xl tracking-wider">{formattedCode}</p>
		{/if}
		<p class="mt-1 text-xs leading-relaxed text-muted">
			{!svg
				? 'Enter 8 digits to generate the QR.'
				: applied
					? 'Scan in Apple Home → Add Accessory.'
					: 'Unsaved code — save to apply.'}
		</p>
		{#if children}
			<div class="mt-3 flex justify-center sm:justify-start">{@render children()}</div>
		{/if}
		{#if payloadUri}
			<details class="disclosure mt-2 border-t-0">
				<summary class="!min-h-0 !py-1 text-[11.5px] font-normal text-muted">Setup URI</summary>
				<p class="break-all font-mono text-[11px] text-muted">{payloadUri}</p>
			</details>
		{/if}
	</div>
</div>
