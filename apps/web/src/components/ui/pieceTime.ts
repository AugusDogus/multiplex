/** Where a piece of a stream really starts, by the time stamps in its own data. */

type Bytes = Uint8Array<ArrayBuffer>;

/** Plex starts the time stamps of every film here, so that none is ever below zero. */
const plexStartSeconds = 10;

const packetBytes = 188;
/** Every track has begun by then: they are woven together in steps of far less than this. */
const packetsRead = 6000;
const ticksPerSecond = 90_000;

/** The boxes directly in `bytes`, by type, each with what is in it. */
function* boxesOf(bytes: Bytes): Generator<readonly [type: string, content: Bytes]> {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let at = 0;
  while (at + 8 <= bytes.length) {
    const type = String.fromCharCode(...bytes.subarray(at + 4, at + 8));
    const short = view.getUint32(at);
    const isLong = short === 1 && at + 16 <= bytes.length;
    const size = isLong
      ? Number(view.getBigUint64(at + 8))
      : short === 0
        ? bytes.length - at
        : short;
    const head = isLong ? 16 : 8;
    if (size < head) return;
    yield [type, bytes.subarray(at + head, at + size)];
    at += size;
  }
}

/** The boxes at the end of `path`, such as `["moov", "trak"]`. */
function find(bytes: Bytes, path: readonly string[]): readonly Bytes[] {
  const [type, ...rest] = path;
  if (type === undefined) return [bytes];
  return [...boxesOf(bytes)].flatMap(([is, content]) => (is === type ? find(content, rest) : []));
}

/** The number at `short` in a box of version 0, or at `long` in one of version 1. */
function numberIn(box: Bytes | undefined, short: number, long: number, isWide = false) {
  if (box === undefined || box.length < 1) return undefined;
  const view = new DataView(box.buffer, box.byteOffset, box.byteLength);
  const isNew = view.getUint8(0) === 1;
  const at = isNew ? long : short;
  if (at + (isNew && isWide ? 8 : 4) > box.length) return undefined;
  return isNew && isWide ? Number(view.getBigUint64(at)) : view.getUint32(at);
}

/** The first time in each track of an MP4 piece, in seconds; `opening` says how each one counts. */
function mp4Times(piece: Bytes, opening: Bytes): readonly number[] {
  const scales = new Map(
    find(opening, ["moov", "trak"]).map((track) => [
      numberIn(find(track, ["tkhd"])[0], 12, 20),
      numberIn(find(track, ["mdia", "mdhd"])[0], 12, 20),
    ]),
  );
  const times = new Map<number, number>();
  for (const run of find(piece, ["moof", "traf"])) {
    const track = numberIn(find(run, ["tfhd"])[0], 4, 4);
    const time = numberIn(find(run, ["tfdt"])[0], 4, 4, true);
    const scale = scales.get(track);
    if (track === undefined || time === undefined || !scale || times.has(track)) continue;
    times.set(track, time / scale);
  }
  return [...times.values()];
}

/** The first time in each track of an MPEG-TS piece, in seconds. */
function tsTimes(piece: Bytes): readonly number[] {
  const times = new Map<number, number>();
  const end = Math.min(piece.length, packetsRead * packetBytes);
  for (let at = 0; at + packetBytes <= end; at += packetBytes) {
    const packet = piece.subarray(at, at + packetBytes);
    const [sync = 0, high = 0, low = 0, flags = 0, extra = 0] = packet;
    if (sync !== 0x47) return [];
    const track = ((high & 0x1f) << 8) | low;
    const startsHere = (high & 0x40) !== 0 && (flags & 0x10) !== 0;
    if (!startsHere || times.has(track)) continue;
    const pes = packet.subarray((flags & 0x20) !== 0 ? 5 + extra : 4);
    const [zero, nought, one, , , , , has = 0] = pes;
    if (zero !== 0 || nought !== 0 || one !== 1 || (has & 0x80) === 0) continue;
    // Pictures are listed in the order they are decoded, and that time comes second.
    const [a = 0, b = 0, c = 0, d = 0, e = 0] = pes.subarray((has & 0x40) !== 0 ? 14 : 9);
    const ticks = (a & 0x0e) * 2 ** 29 + (b << 22) + ((c & 0xfe) << 14) + (d << 7) + (e >> 1);
    times.set(track, ticks / ticksPerSecond);
  }
  return [...times.values()];
}

export const PieceTime = {
  /**
   * Seconds into the film at which `piece` starts, or undefined when it does not say. `opening` is
   * what an MP4 stream sends ahead of its pieces.
   */
  of: (piece: ArrayBuffer, opening: ArrayBuffer | undefined): number | undefined => {
    const bytes = new Uint8Array(piece);
    const times = opening === undefined ? tsTimes(bytes) : mp4Times(bytes, new Uint8Array(opening));
    return times.length === 0 ? undefined : Math.min(...times) - plexStartSeconds;
  },
} as const;
