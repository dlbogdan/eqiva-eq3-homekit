/**
 * The one decision behind the poll-interval field: does this text name a number the
 * board will accept, and what does the person need to know before applying it.
 *
 * It lives here rather than in the page because it is the part with consequences: a
 * poll is a BLE session with the lock, roughly 3 s of radio each time, and the board
 * stores the interval in a 16-bit field. A value that large or larger is either
 * refused or wrapped by the endpoint, so the field has to say no first.
 */

/** The endpoint's `pollIntervalSec` is a uint16_t; above this it would wrap. */
export const POLL_INTERVAL_MAX = 65535;

export interface PollIntervalDecision {
    /** False means the value must not be sent. */
    valid: boolean;
    /** The number the text names; 0 when the text is not a number at all. */
    seconds: number;
    /** What to show under the field: an error, a cost, or nothing. */
    note: string;
}

export function judgePollInterval(text: string, saving = false): PollIntervalDecision {
    const trimmed = text.trim();
    if (!/^\d{1,5}$/.test(trimmed)) {
        return { valid: false, seconds: 0, note: `0 to ${POLL_INTERVAL_MAX} seconds.` };
    }
    const seconds = Number.parseInt(trimmed, 10);
    if (seconds > POLL_INTERVAL_MAX) {
        // Reachable only if the field's length check is changed: 5 digits already
        // admit 99999. Named here so the wrap is never what reaches the board.
        return { valid: false, seconds, note: `Above ${POLL_INTERVAL_MAX} the board wraps the value.` };
    }
    if (saving) {
        return { valid: true, seconds, note: 'Saving\u2026' };
    }
    if (seconds === 0) {
        return { valid: true, seconds, note: 'No polling: the lock is only read when someone asks.' };
    }
    if (seconds < 60) {
        return {
            valid: true,
            seconds,
            note: 'Under a minute wakes a sleeping lock constantly, and every session costs about 3 s of radio.',
        };
    }
    if (seconds < 3600) {
        return { valid: true, seconds, note: 'Every session costs the lock about 3 s of radio.' };
    }
    return { valid: true, seconds, note: '' };
}

/** The words shown after a save, from the value the board answered with. */
export function pollIntervalSaved(seconds: number): string {
    return seconds === 0 ? 'Polling off: the lock is read only on request.' : `Polling every ${seconds} s.`;
}

/** One-line description of what the board is currently doing, for the field's hint. */
export function pollIntervalShown(seconds: number | null): string {
    if (seconds === null) {
        return '';
    }
    return seconds === 0 ? 'board: off' : `board: every ${seconds} s`;
}
