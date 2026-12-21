import type { Hooks } from 'sv-router';
import type { ActionsConfig } from '$lib/types/api';
import { fetchJson } from '$lib/services/api';
import { setLoadingState } from '$lib/stores/system.svelte';

declare module 'sv-router' {
	interface RouteMeta {
		triggersData?: { actions: ActionsConfig | null; error: string | null };
	}
}

export default {
	async beforeLoad({ meta }) {
		try {
			setLoadingState(true);
			const res = await fetchJson<any>('/config?type=actions');
			if (!res.success) throw new Error(res.error);
			meta.triggersData = { actions: res.data as ActionsConfig, error: null };
		} catch (error) {
			console.error('Failed to load actions:', error);
			meta.triggersData = {
				actions: null,
				error: error instanceof Error ? error.message : 'Unknown error'
			};
		} finally {
			setLoadingState(false);
		}
	}
} satisfies Hooks;
