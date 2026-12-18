<script lang="ts">
	import AppHardware from '$lib/components/AppHardware.svelte';
	import { route } from 'sv-router/generated';
	import { systemInfo } from '$lib/stores/system.svelte.js';
</script>

<AppHardware
	misc={route.meta.hardwareData?.misc}
	eth={route.meta.hardwareData?.eth}
	nfcPresets={route.meta.hardwareData?.nfcPresets}
	error={route.meta.hardwareData?.error}
	nfcConnected={systemInfo.nfc_connected}
/>
