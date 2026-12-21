import type { Hooks } from 'sv-router';
import type { MiscConfig } from '$lib/types/api';
import { fetchJson } from '$lib/services/api';
import { setLoadingState } from '$lib/stores/system.svelte';

declare module 'sv-router' {
	interface RouteMeta {
		keypadData?: { misc: MiscConfig | null; error: string | null };
	}
}

export default {
	async beforeLoad({ meta }) {
		try {
			setLoadingState(true);
			const res = await fetchJson<any>('/config?type=misc');
			if (!res.success) throw new Error(res.error);
			meta.keypadData = { misc: res.data as MiscConfig, error: null };
		} catch (error) {
			console.error('Failed to load keypad config:', error);
			meta.keypadData = {
				misc: null,
				error: error instanceof Error ? error.message : 'Unknown error'
			};
		} finally {
			setLoadingState(false);
		}
	}
} satisfies Hooks;
