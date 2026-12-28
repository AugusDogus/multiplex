/** What each packet of a stream was numbered last, by PID. */
type Counters = Map<number, number>;
/**
 * Moves the clocks of a segment on by some 90 kHz ticks and numbers its packets, in place. Only for
 * our fixed, payload-bearing MPEG-TS fixtures (H.264 without B-frames, AAC, PTS only).
 */
export function retime(bytes: Uint8Array<ArrayBuffer>, ticks: number, counters: Counters) {
  for (let offset = 0; offset < bytes.length; offset += 188) {
    const p = new DataView(bytes.buffer, bytes.byteOffset + offset, 188);
    const pid = p.getUint16(1) & 0x1fff;
    const flags = p.getUint8(3);
    const sequence = counters.get(pid) ?? 0;
    p.setUint8(3, (flags & 0xf0) | sequence);
    counters.set(pid, (sequence + 1) % 16);
    const adaptation = flags & 0x20 ? p.getUint8(4) + 1 : 0;
    if (adaptation > 1 && p.getUint8(5) & 0x10) {
      // PCR base spans 33 bits, followed by reserved bits and the extension.
      p.setUint32(6, p.getUint32(6) + ticks / 2);
    }
    const pes = 4 + adaptation;
    if (!(p.getUint8(1) & 0x40) || p.getUint16(pes) !== 0 || p.getUint8(pes + 2) !== 1) continue;
    // PTS is split into 3, 15 and 15 bits separated by marker bits.
    const at = pes + 9;
    const high = (p.getUint8(at) >> 1) & 7;
    const mid = p.getUint16(at + 1) >> 1;
    const low = p.getUint16(at + 3) >> 1;
    const pts = (high * 32768 + mid) * 32768 + low + ticks;
    p.setUint8(at, 0x21 | ((Math.floor(pts / 2 ** 30) & 7) << 1));
    p.setUint16(at + 1, ((pts >>> 15) << 1) | 1);
    p.setUint16(at + 3, (pts << 1) | 1);
  }
}
// A raw tuner stream has no HLS discontinuity tags on loop.
export function tunerStream(clip: (index: number) => Bun.BunFile) {
  const counters: Counters = new Map();
  let index = Math.floor(Date.now() / 2000) % 4;
  let cancelled = false;
  return new ReadableStream<Uint8Array>({
    async pull(controller) {
      const bytes = await clip(index).bytes();
      if (cancelled) return;
      const ticks = Math.floor(index++ / 4) * 8 * 90000;
      retime(bytes, ticks, counters);
      controller.enqueue(bytes);
      await Bun.sleep(2000);
    },
    cancel() {
      cancelled = true;
    },
  });
}
