/**
 * Client-side mirror of the board's Key Card parser (components/eqiva/src/key_card.cpp).
 *
 * Kept deliberately small and matching: the board is still the one that decides,
 * this only exists so the phone can say "that is the short serial, not the QR"
 * before a request is sent, and so the user can see which lock a code refers to
 * before registering it. If the two ever disagree, the board wins - so nothing
 * here may be treated as a gate, only as a preview.
 */

const ADDRESS_HEX_LEN = 12;
const CARD_KEY_HEX_LEN = 32;
const SERIAL_LEN = 10;

const hex = (value: string) => /^[0-9A-F]+$/.test(value);
const serialChar = (c: string) => /[0-9A-Z]/.test(c);
// Both cards seen so far print the same 10-character form under the QR: three
// letters and seven digits (AAA0000000, BBB1111111 - synthetic). Anything else of that
// length is not claimed to be a serial, so a mistyped code keeps the general
// "unrecognised" message instead of a confident wrong explanation.
const looksLikeVendorSerial = (value: string) => /^[A-Z]{3}[0-9]{7}$/.test(value);

export interface KeyCardPreview {
  /** True when the board would accept this code as a full payload. */
  ok: boolean;
  /** Human reason, worded like the firmware's own messages where they overlap. */
  error?: string;
  /** "00:1A:22:18:44:E2" style, only when the code carries an address. */
  address?: string;
  serial?: string;
  /** True when only the 32-character card key was given: the board refuses to pair on that. */
  addressless: boolean;
  /** True when the text looks like the short code printed under the QR. */
  looksLikeSerial: boolean;
}

/** Same normalisation as the firmware: separators dropped, upper-cased. */
function normalise(input: string): string {
  return input.replace(/[\s\-_.:]/g, '').toUpperCase();
}

export function describeKeyCard(input: string): KeyCardPreview {
  const s = normalise(input.trim());

  if (s.length === 0) {
    return { ok: false, addressless: false, looksLikeSerial: false, error: 'The code field is empty.' };
  }

  if (s.length === SERIAL_LEN && looksLikeVendorSerial(s)) {
    return {
      ok: false,
      addressless: false,
      looksLikeSerial: true,
      error: 'That is the short code printed under the QR, not the QR itself. Scan the larger QR.',
    };
  }

  if (s.length >= ADDRESS_HEX_LEN + 2 && s[0] === 'M' && hex(s.slice(1, 1 + ADDRESS_HEX_LEN)) && s[1 + ADDRESS_HEX_LEN] === 'K') {
    const tail = s.slice(2 + ADDRESS_HEX_LEN);
    if (tail.length < CARD_KEY_HEX_LEN) {
      return { ok: false, addressless: false, looksLikeSerial: false, error: "The card key after 'K' is shorter than 32 characters." };
    }
    const keyHex = tail.slice(0, CARD_KEY_HEX_LEN);
    if (!hex(keyHex)) {
      return { ok: false, addressless: false, looksLikeSerial: false, error: 'The card key must be 32 hexadecimal characters.' };
    }
    const serial = tail.slice(CARD_KEY_HEX_LEN);
    if (serial.length > 0 && serial.length !== SERIAL_LEN) {
      return { ok: false, addressless: false, looksLikeSerial: false, error: 'The serial must be exactly 10 characters when present.' };
    }
    if (serial.length === SERIAL_LEN && ![...serial].every(serialChar)) {
      return { ok: false, addressless: false, looksLikeSerial: false, error: 'The serial contains a character outside 0-9 and A-Z.' };
    }
    const raw = s.slice(1, 1 + ADDRESS_HEX_LEN);
    return {
      ok: true,
      addressless: false,
      looksLikeSerial: false,
      address: `${raw.slice(0, 2)}:${raw.slice(2, 4)}:${raw.slice(4, 6)}:${raw.slice(6, 8)}:${raw.slice(8, 10)}:${raw.slice(10, 12)}`,
      serial: serial.length === SERIAL_LEN ? serial : undefined,
    };
  }

  const bare = s.startsWith('K') ? s.slice(1) : s;
  if (bare.length === CARD_KEY_HEX_LEN && hex(bare)) {
    return {
      ok: false,
      addressless: true,
      looksLikeSerial: false,
      error: 'That code carries a card key but no lock address. The board will not pair against an unknown door - use the full payload from the QR.',
    };
  }

  return {
    ok: false,
    addressless: false,
    looksLikeSerial: false,
    error: 'Unrecognised code. Scan the QR on the Key Card, or paste its full payload: M<12 hex>K<32 hex><serial>.',
  };
}
