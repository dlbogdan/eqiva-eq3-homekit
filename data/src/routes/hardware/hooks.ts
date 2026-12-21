import type { Hooks } from 'sv-router';
import type { MiscConfig, EthConfig, NfcGpioPinsPreset } from '$lib/types/api';
import { fetchJson } from '$lib/services/api';
import { setLoadingState } from '$lib/stores/system.svelte';

declare module 'sv-router' {
	interface RouteMeta {
		hardwareData?: {
			misc: MiscConfig | null;
			eth: EthConfig | null;
			nfcPresets: NfcGpioPinsPreset | null;
			error: string | null;
		};
	}
}

export default {
	async beforeLoad({ meta }) {
		try {
			setLoadingState(true);
			const [miscRes, ethRes, nfcRes] = await Promise.all([
				fetchJson<any>('/config?type=misc'),
				fetchJson<any>('/eth_get_config'),
				fetchJson<any>('/nfc_get_presets')
			]);
			if (!miscRes.success || !ethRes.success || !nfcRes.success) {
				throw new Error(miscRes.error || ethRes.error || nfcRes.error);
			}
			meta.hardwareData = {
				misc: miscRes.data as MiscConfig,
				eth: ethRes.data as EthConfig,
				nfcPresets: nfcRes.data as NfcGpioPinsPreset,
				error: null
			};
		} catch (error) {
			console.error('Failed to load hardware config:', error);
			meta.hardwareData = {
				misc: null,
				eth: null,
				nfcPresets: null,
				error: error instanceof Error ? error.message : 'Unknown error'
			};
		} finally {
			setLoadingState(false);
		}
	}
} satisfies Hooks;
