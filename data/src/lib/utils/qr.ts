/**
 * Fixed-size QR encoder for the 19-character HomeKit setup payload.
 * Version 1-M (21x21), alphanumeric mode, mask 0, one Reed-Solomon block.
 * Replaces qrcode-generator (~7 KB gzipped) for the only QR this UI draws.
 */

const ALNUM = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:';
// Generator polynomial for 10 EC codewords.
const DIVISOR = [216, 194, 159, 111, 199, 94, 95, 113, 157, 193];
const SIZE = 21;

function mul(x: number, y: number): number {
	let z = 0;
	for (let i = 7; i >= 0; i--) z = ((z << 1) ^ ((z >>> 7) * 0x11d)) ^ (((y >>> i) & 1) * x);
	return z & 0xff;
}

function encode(text: string): boolean[][] | null {
	if (text.length === 0 || text.length > 20) return null;
	const values = Array.from(text, (ch) => ALNUM.indexOf(ch));
	if (values.some((v) => v < 0)) return null;

	const bits: number[] = [];
	const push = (v: number, n: number) => {
		for (let i = n - 1; i >= 0; i--) bits.push((v >>> i) & 1);
	};
	push(2, 4);
	push(text.length, 9);
	for (let i = 0; i < values.length; i += 2) {
		if (i + 1 < values.length) push(values[i] * 45 + values[i + 1], 11);
		else push(values[i], 6);
	}
	while (bits.length % 8) bits.push(0);
	const data: number[] = [];
	for (let i = 0; i < bits.length; i += 8) {
		let b = 0;
		for (let j = 0; j < 8; j++) b = (b << 1) | bits[i + j];
		data.push(b);
	}
	for (let i = 0; data.length < 16; i++) data.push(i & 1 ? 0x11 : 0xec);
	const ec = new Array<number>(10).fill(0);
	for (const byte of data) {
		const factor = byte ^ (ec.shift() as number);
		ec.push(0);
		for (let i = 0; i < 10; i++) ec[i] ^= mul(DIVISOR[i], factor);
	}
	const words = data.concat(ec);

	const mod: (boolean | null)[][] = Array.from({ length: SIZE }, () =>
		new Array<boolean | null>(SIZE).fill(null)
	);
	const fn: boolean[][] = Array.from({ length: SIZE }, () => new Array<boolean>(SIZE).fill(false));
	const set = (x: number, y: number, dark: boolean) => {
		if (x >= 0 && y >= 0 && x < SIZE && y < SIZE) {
			mod[y][x] = dark;
			fn[y][x] = true;
		}
	};
	for (let i = 0; i < SIZE; i++) {
		set(6, i, i % 2 === 0);
		set(i, 6, i % 2 === 0);
	}
	for (const [cx, cy] of [
		[3, 3],
		[SIZE - 4, 3],
		[3, SIZE - 4]
	]) {
		for (let dy = -4; dy <= 4; dy++) {
			for (let dx = -4; dx <= 4; dx++) {
				const d = Math.max(Math.abs(dx), Math.abs(dy));
				set(cx + dx, cy + dy, d !== 2 && d !== 4);
			}
		}
	}
	// Format bits for EC level M (00) and mask 0, XORed with 0x5412.
	const fmt = 0x5412;
	const bit = (i: number) => ((fmt >>> i) & 1) !== 0;
	for (let i = 0; i <= 5; i++) set(8, i, bit(i));
	set(8, 7, bit(6));
	set(8, 8, bit(7));
	set(7, 8, bit(8));
	for (let i = 9; i < 15; i++) set(14 - i, 8, bit(i));
	for (let i = 0; i < 8; i++) set(SIZE - 1 - i, 8, bit(i));
	for (let i = 8; i < 15; i++) set(8, SIZE - 15 + i, bit(i));
	set(8, SIZE - 8, true);

	let index = 0;
	for (let right = SIZE - 1; right >= 1; right -= 2) {
		if (right === 6) right = 5;
		const upward = ((right + 1) & 2) === 0;
		for (let vert = 0; vert < SIZE; vert++) {
			for (let j = 0; j < 2; j++) {
				const x = right - j;
				const y = upward ? SIZE - 1 - vert : vert;
				if (fn[y][x]) continue;
				let dark = false;
				if (index < words.length * 8) {
					dark = ((words[index >>> 3] >>> (7 - (index & 7))) & 1) !== 0;
				}
				index++;
				if ((x + y) % 2 === 0) dark = !dark;
				mod[y][x] = dark;
			}
		}
	}
	return mod as boolean[][];
}

export function qrSvg(text: string): string | null {
	const mod = encode(text);
	if (!mod) return null;
	const view = SIZE + 8;
	let path = '';
	for (let y = 0; y < SIZE; y++) {
		for (let x = 0; x < SIZE; x++) {
			if (mod[y][x]) path += `M${x + 4} ${y + 4}h1v1h-1z`;
		}
	}
	return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${view} ${view}" shape-rendering="crispEdges"><rect width="${view}" height="${view}" fill="#fff"/><path d="${path}" fill="#000"/></svg>`;
}
