export interface ConfirmOptions {
	title: string;
	message: string;
	confirmLabel?: string;
	cancelLabel?: string;
	danger?: boolean;
}

export const confirmUi = $state<{
	request: (ConfirmOptions & { id: number }) | null;
}>({ request: null });

let resolver: ((confirmed: boolean) => void) | null = null;
let nextId = 0;

/** Ask the user to confirm an action. Resolves true only on explicit confirmation. */
export function confirm(options: ConfirmOptions): Promise<boolean> {
	// A second request while one is open replaces it; the older one is cancelled.
	if (resolver) {
		const previous = resolver;
		resolver = null;
		previous(false);
	}
	return new Promise<boolean>((resolve) => {
		resolver = resolve;
		confirmUi.request = { ...options, id: ++nextId };
	});
}

export function settleConfirm(confirmed: boolean): void {
	const resolve = resolver;
	resolver = null;
	confirmUi.request = null;
	resolve?.(confirmed);
}
