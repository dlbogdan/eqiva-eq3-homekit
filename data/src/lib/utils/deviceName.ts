export const MAX_DEVICE_NAME_LENGTH = 64;
export const MAX_DEVICE_IDENTIFIER_LENGTH = 31;

function isAsciiAlnum(code: number): boolean {
	return (code >= 0x30 && code <= 0x39) || (code >= 0x41 && code <= 0x5a) || (code >= 0x61 && code <= 0x7a);
}

/**
 * Derive the hostname/MQTT identifier from the display name. Mirrors
 * main/include/DeviceIdentity.hpp::makeIdentifier so the Network settings
 * preview matches what the firmware applies after saving.
 */
export function deviceIdentifier(displayName: string): string {
	let out = '';
	let pendingSeparator = false;
	for (const char of displayName) {
		const code = char.codePointAt(0) ?? 0;
		if (isAsciiAlnum(code)) {
			if (pendingSeparator) {
				if (out.length + 2 > MAX_DEVICE_IDENTIFIER_LENGTH) break;
				out += '-';
				pendingSeparator = false;
			}
			if (out.length >= MAX_DEVICE_IDENTIFIER_LENGTH) break;
			out += char;
		} else if (out.length > 0) {
			pendingSeparator = true;
		}
	}
	return out;
}

/** Trim the same ASCII whitespace the firmware trims from a device name. */
export function trimDeviceName(displayName: string): string {
	return displayName.replace(/^[\t\n\v\f\r ]+|[\t\n\v\f\r ]+$/g, '');
}
