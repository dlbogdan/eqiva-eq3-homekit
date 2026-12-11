/**
 * Turn a phone photo into the text of the QR code it contains.
 *
 * Deliberately photo-in, text-out - not a live viewfinder. `getUserMedia()` is
 * refused in a non-secure context, and the captive portal is plain
 * `http://192.168.4.1`, so a continuous camera preview is not available on the
 * page that matters most. What *is* available everywhere is the file input with
 * `capture="environment"`, which hands over the OS camera sheet and a photo.
 *
 * The jsQR decoder is a dynamic import, not a static one: measured 2026-12-11
 * it is 45,735 B gzipped, more than half the vendor chunk and the heaviest
 * single dependency in the UI, while only this flow needs it. As its own lazy
 * chunk no other page downloads it; the cost is one extra request, made behind
 * the camera sheet, the first time someone picks a photo.
 *
 * The photo is downscaled before decoding. An iPhone hands back 4032x3004, and
 * decoding that directly costs seconds and can stall the tab; the QR in that
 * frame is a few hundred pixels wide, so 900 px on the long side is more than
 * enough and decodes in a few hundred milliseconds.
 */

const MAX_SIDE = 900;

export interface QrPhotoResult {
  /** The decoded text, or null when the photo holds no readable QR code. */
  text: string | null;
  /** Size the photo was decoded at, for the "try again" message. */
  width: number;
  height: number;
}

export class QrImageError extends Error {}

export async function decodeQrFromPhoto(photo: Blob): Promise<QrPhotoResult> {
  // Start the chunk fetch now so it overlaps the downscale below. The no-op
  // catch keeps a failed fetch from also surfacing as an unhandled rejection
  // when image processing throws first; the await still raises it.
  const decoder = import('jsqr');
  decoder.catch(() => {});

  let bitmap: ImageBitmap;
  try {
    // The browser decodes the container for us, which matters more than it
    // sounds: an iPhone photo is JPEG or HEIC depending on settings, and both
    // are image formats the browser already speaks. A JPEG or HEIC decoder on
    // the board would not be.
    bitmap = await createImageBitmap(photo);
  } catch {
    throw new QrImageError('The phone gave us an image this browser cannot open.');
  }

  const scale = Math.min(1, MAX_SIDE / Math.max(bitmap.width, bitmap.height));
  const width = Math.max(1, Math.round(bitmap.width * scale));
  const height = Math.max(1, Math.round(bitmap.height * scale));

  const canvas = document.createElement('canvas');
  canvas.width = width;
  canvas.height = height;
  const context = canvas.getContext('2d', { willReadFrequently: true });
  if (context === null) {
    bitmap.close?.();
    throw new QrImageError('This browser refused to read the photo.');
  }
  context.drawImage(bitmap, 0, 0, width, height);
  bitmap.close?.();

  const { data } = context.getImageData(0, 0, width, height);
  // jsQR locates the three finder patterns, so a photo rotated by 90, 180 or
  // 270 degrees still decodes. A mirror image does not, which is why the input
  // that feeds this asks for the rear camera.
  const { default: jsQR } = await decoder;
  const found = jsQR(new Uint8ClampedArray(data.buffer), width, height);
  return { text: found?.data ?? null, width, height };
}
