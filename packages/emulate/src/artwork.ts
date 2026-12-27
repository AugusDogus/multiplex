import { crc32, deflateSync } from "node:zlib";

/** Longest side drawn; larger requests keep their aspect ratio, as clients scale to fit anyway. */
const maxSide = 1280;
const signature = Uint8Array.of(137, 80, 78, 71, 13, 10, 26, 10);

/** FNV-1a: a stable 32-bit seed, so an item looks the same on every client and every run. */
function seedOf(text: string) {
  let hash = 0x811c9dc5;
  for (let i = 0; i < text.length; i++) hash = Math.imul(hash ^ text.charCodeAt(i), 0x01000193);
  return hash >>> 0;
}

/** Clients may send an absolute URL or add a token; only the path names the artwork. */
function artworkPath(source: string) {
  const base = "http://pms";
  return URL.canParse(source, base) ? new URL(source, base).pathname : source;
}

function chunk(type: string, data: Uint8Array) {
  const out = Buffer.alloc(data.length + 12);
  out.writeUInt32BE(data.length, 0);
  out.write(type, 4, "latin1");
  out.set(data, 8);
  out.writeUInt32BE(crc32(out.subarray(4, data.length + 8)), data.length + 8);
  return out;
}

/** One 0-255 channel of an HSL colour (hue in degrees). */
function channel(hue: number, saturation: number, lightness: number, offset: number) {
  const k = (offset + hue / 30) % 12;
  const a = saturation * Math.min(lightness, 1 - lightness);
  return Math.round(255 * (lightness - a * Math.max(-1, Math.min(k - 3, 9 - k, 1))));
}

/** A 256-step ramp from a bright hue to a dark neighbouring one. */
function palette(seed: number) {
  const hue = seed % 360;
  const shift = 30 + ((seed >>> 9) % 70);
  const colors = new Uint8Array(256 * 3);
  for (let i = 0; i < 256; i++) {
    const t = i / 255;
    [0, 8, 4].forEach((offset, c) => {
      colors[i * 3 + c] = channel((hue + shift * t) % 360, 0.65, 0.68 - 0.58 * t, offset);
    });
  }
  return colors;
}

/**
 * Deterministic poster or backdrop for a Plex image path: a diagonal gradient behind a disc,
 * coloured and placed by the path. It is an indexed PNG because native image loaders do not
 * decode SVG. `blur` softens the disc's edge.
 */
export function artworkPng(source: string, width: number, height: number, blur = 0) {
  const scale = Math.min(1, maxSide / Math.max(width, height));
  const w = Math.max(1, Math.round(width * scale));
  const h = Math.max(1, Math.round(height * scale));
  const seed = seedOf(artworkPath(source));
  const short = Math.min(w, h);
  const centerX = w * (0.3 + ((seed >>> 3) % 41) / 100);
  const centerY = h * (0.3 + ((seed >>> 13) % 31) / 100);
  const radius = short * (0.24 + ((seed >>> 21) % 13) / 100);
  const edge = 1.5 + (blur / 100) * short;

  const rows = new Uint8Array((w + 1) * h);
  for (let y = 0; y < h; y++) {
    // Each row starts with its filter type; 0 leaves the indexes as they are.
    const row = y * (w + 1) + 1;
    for (let x = 0; x < w; x++) {
      const shade = 40 + 215 * ((0.75 * y) / h + (0.25 * x) / w);
      const inside = (radius - Math.hypot(x - centerX, y - centerY)) / edge + 0.5;
      rows[row + x] = Math.max(0, shade - 40 * Math.min(1, Math.max(0, inside)));
    }
  }

  const header = Buffer.alloc(13);
  header.writeUInt32BE(w, 0);
  header.writeUInt32BE(h, 4);
  // 8 bits per pixel, colour type 3 (indexed), then default compression, filter and interlace.
  header.set([8, 3, 0, 0, 0], 8);
  return Buffer.concat([
    signature,
    chunk("IHDR", header),
    chunk("PLTE", palette(seed)),
    chunk("IDAT", deflateSync(rows, { level: 1 })),
    chunk("IEND", new Uint8Array()),
  ]);
}

const letters: Readonly<Record<string, readonly number[]>> = {
  A: [14, 17, 17, 31, 17, 17, 17],
  F: [31, 16, 16, 30, 16, 16, 16],
  T: [31, 4, 4, 4, 4, 4, 4],
  E: [31, 16, 16, 30, 16, 16, 31],
  R: [30, 17, 17, 30, 20, 18, 17],
  G: [14, 17, 16, 23, 17, 17, 14],
  L: [16, 16, 16, 16, 16, 16, 31],
  O: [14, 17, 17, 17, 17, 17, 14],
  W: [17, 17, 17, 21, 21, 27, 17],
};

/** "AFTERGLOW" in light letters on a clear background, as large as fits. */
export function logoPng(width: number, height: number) {
  const word = "AFTERGLOW";
  const across = word.length * 6 - 1;
  const w = Math.min(width, Math.floor((height * across) / 7));
  const h = Math.max(1, Math.round((w * 7) / across));
  const rows = new Uint8Array((w * 4 + 1) * h);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const column = Math.floor((x * across) / w);
      const line = letters[word[Math.floor(column / 6)] ?? ""]?.[Math.floor((y * 7) / h)] ?? 0;
      const on = column % 6 < 5 && (line >> (4 - (column % 6))) & 1;
      rows.set(
        on ? [255, 214 - Math.round((90 * y) / h), 120, 255] : [0, 0, 0, 0],
        y * (w * 4 + 1) + 1 + x * 4,
      );
    }
  }
  const header = Buffer.alloc(13);
  header.writeUInt32BE(w, 0);
  header.writeUInt32BE(h, 4);
  // 8 bits a channel, colour type 6 (RGBA).
  header.set([8, 6, 0, 0, 0], 8);
  return Buffer.concat([
    signature,
    chunk("IHDR", header),
    chunk("IDAT", deflateSync(rows)),
    chunk("IEND", new Uint8Array()),
  ]);
}
