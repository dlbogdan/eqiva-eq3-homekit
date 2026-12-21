import type { Hooks } from 'sv-router';
import type { HKInfo, MiscConfig } from '$lib/types/api';
import { fetchJson } from '$lib/services/api';
import { setLoadingState } from '$lib/stores/system.svelte';

declare module 'sv-router' {
	interface RouteMeta {
		homekitData?: {
			misc: MiscConfig | null;
			hkInfo: HKInfo | null;
			error: string | null;
		};
	}
}

export default {
	async beforeLoad({ meta }) {
		try {
			setLoadingState(true);
			const [miscRes, hkRes] = await Promise.all([
				fetchJson<any>('/config?type=misc'),
				fetchJson<any>('/config?type=hkinfo')
			]);
			if (!miscRes.success) throw new Error(miscRes.error);
			meta.homekitData = {
				misc: miscRes.data as MiscConfig,
				hkInfo: hkRes.success ? (hkRes.data as HKInfo) : null,
				error: hkRes.success ? null : (hkRes.error ?? 'Could not read HomeKey reader information')
			};
		} catch (error) {
			console.error('Failed to load Apple Home config:', error);
			meta.homekitData = {
				misc: null,
				hkInfo: null,
				error: error instanceof Error ? error.message : 'Unknown error'
			};
		} finally {
			setLoadingState(false);
		}
	}
} satisfies Hooks;
