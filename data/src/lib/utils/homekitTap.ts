export type TapAction = 'toggle' | 'lock' | 'unlock';

/**
 * Firmware checks lockAlwaysUnlock before lockAlwaysLock, so legacy configs with
 * both set behave as unlock. Keep the UI reading the same effective choice.
 */
export function tapActionFromConfig(config: {
	lockAlwaysLock: boolean;
	lockAlwaysUnlock: boolean;
}): TapAction {
	if (config.lockAlwaysUnlock) return 'unlock';
	if (config.lockAlwaysLock) return 'lock';
	return 'toggle';
}

export function applyTapAction(action: TapAction): {
	lockAlwaysLock: boolean;
	lockAlwaysUnlock: boolean;
} {
	return {
		lockAlwaysLock: action === 'lock',
		lockAlwaysUnlock: action === 'unlock'
	};
}
