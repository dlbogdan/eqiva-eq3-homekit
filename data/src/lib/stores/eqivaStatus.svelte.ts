import { getEqivaStatus, type EqivaStatus } from '$lib/services/eqiva';

interface EqivaStatusState {
	status: EqivaStatus | null;
	error: string;
	loading: boolean;
	lastAttemptAt: number;
}

export const eqivaStatusState = $state<EqivaStatusState>({
	status: null,
	error: '',
	loading: false,
	lastAttemptAt: 0
});

let inFlight: Promise<EqivaStatus | null> | null = null;
let lastLoadedAt = 0;

const CACHE_MS = 1000;
const MIN_RETRY_MS = 2000;
const DEFAULT_TIMEOUT_MS = 4000;

function isAbort(err: unknown) {
	return Boolean(err && typeof err === 'object' && 'name' in err && err.name === 'AbortError');
}

/**
 * One shared status request for the whole app.
 *
 * The classic board has a tiny single HTTP task and a small socket pool. Every
 * component asking for /eqiva/status independently used to queue slow, hanging
 * requests; the old 5 s poll added more even while one was still open. This
 * coalesces concurrent callers, aborts a stalled request, and returns the cached
 * snapshot for rapid follow-up reads.
 */
export function refreshEqivaStatus(
	options: { force?: boolean; timeoutMs?: number } = {}
): Promise<EqivaStatus | null> {
	const force = options.force ?? false;
	const timeoutMs = options.timeoutMs ?? DEFAULT_TIMEOUT_MS;
	if (inFlight) return inFlight;

	const now = Date.now();
	if (!force) {
		if (eqivaStatusState.status && now - lastLoadedAt < CACHE_MS) {
			return Promise.resolve(eqivaStatusState.status);
		}
		if (!eqivaStatusState.status && now - eqivaStatusState.lastAttemptAt < MIN_RETRY_MS) {
			return Promise.resolve(null);
		}
	}

	const controller = new AbortController();
	const timeout = setTimeout(() => controller.abort(), timeoutMs);
	eqivaStatusState.lastAttemptAt = now;
	eqivaStatusState.loading = true;

	inFlight = (async () => {
		try {
			const next = await getEqivaStatus(controller.signal);
			eqivaStatusState.status = next;
			eqivaStatusState.error = '';
			lastLoadedAt = Date.now();
			return next;
		} catch (err) {
			eqivaStatusState.error = isAbort(err)
				? 'The board did not answer in time.'
				: err instanceof Error
					? err.message
					: String(err);
			return null;
		} finally {
			clearTimeout(timeout);
			eqivaStatusState.loading = false;
			inFlight = null;
		}
	})();

	return inFlight;
}
