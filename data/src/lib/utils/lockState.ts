/**
 * Presentation of the lock's reported state. This module does not infer motion or
 * completion: confirmed position, a pending request, and movement stay distinct.
 */
export type LockArt =
	| 'locked'
	| 'unlocked'
	| 'moving'
	| 'checking'
	| 'unknown'
	| 'jammed'
	| 'calibration'
	| 'unpaired';

export type LockTone = 'neutral' | 'accent' | 'warn' | 'error';

export interface LockStateInput {
	registered: boolean;
	credentialConfirmed?: boolean;
	credentialSuspect?: boolean;
	pendingPairing?: boolean;
	calibrationNeeded?: boolean;
	inMotion: boolean;
	verifiedState: number;
	requestedTarget?: number;
}

export interface LockView {
	art: LockArt;
	label: string;
	tone: LockTone;
	/** A target is requested but the lock has not reported movement yet. */
	pending: boolean;
	/** Name of the requested target while waiting, or empty. */
	target: string;
}

const POSITIONS: Record<number, { art: LockArt; label: string; tone: LockTone }> = {
	[-1]: { art: 'unknown', label: 'Not verified', tone: 'neutral' },
	0: { art: 'unlocked', label: 'Unlocked', tone: 'accent' },
	1: { art: 'locked', label: 'Locked', tone: 'accent' },
	2: { art: 'jammed', label: 'Jammed', tone: 'error' },
	3: { art: 'unknown', label: 'Unknown', tone: 'neutral' }
};

export function positionName(code: number | undefined): string {
	return POSITIONS[code ?? -1]?.label ?? `Code ${code}`;
}

export function presentLock(status: LockStateInput | null): LockView {
	if (!status) {
		return { art: 'checking', label: 'Checking…', tone: 'neutral', pending: false, target: '' };
	}

	const wanted = status.requestedTarget;
	const target =
		wanted !== undefined && wanted !== status.verifiedState ? positionName(wanted) : '';

	if (status.inMotion) {
		return { art: 'moving', label: 'Moving', tone: 'accent', pending: true, target };
	}

	if (status.calibrationNeeded) {
		return {
			art: 'calibration',
			label: 'Calibration needed',
			tone: 'warn',
			pending: false,
			target: ''
		};
	}

	if (!status.registered) {
		return status.pendingPairing
			? { art: 'unpaired', label: 'Pairing pending', tone: 'warn', pending: false, target: '' }
			: { art: 'unpaired', label: 'Not registered', tone: 'neutral', pending: false, target: '' };
	}

	if (status.credentialSuspect) {
		return {
			art: 'unpaired',
			label: 'Credential rejected',
			tone: 'error',
			pending: false,
			target: ''
		};
	}

	const position = POSITIONS[status.verifiedState] ?? POSITIONS[3];
	return {
		art: position.art,
		label: position.label,
		tone: position.tone,
		pending: Boolean(target),
		target
	};
}
