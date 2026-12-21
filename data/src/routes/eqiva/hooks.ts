import type { Hooks } from 'sv-router';
import { setLoadingState } from '$lib/stores/system.svelte';
import { refreshEqivaStatus } from '$lib/stores/eqivaStatus.svelte';

// Prefetch the shared lock snapshot before the page renders. This keeps a quick
// board response from showing a "Checking…" card first, and the shared store makes
// sure the route hook and every lock component use the same single request.
export default {
	async beforeLoad() {
		try {
			setLoadingState(true);
			await refreshEqivaStatus({ timeoutMs: 1500 });
		} finally {
			setLoadingState(false);
		}
	}
} satisfies Hooks;
