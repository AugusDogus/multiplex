import { expect, test } from "bun:test";
import { PieceTime } from "./pieceTime";

const u32 = (n: number) => [n >>> 24, (n >>> 16) & 255, (n >>> 8) & 255, n & 255];
const box = (type: string, ...content: readonly number[][]): number[] => {
  const inside = content.flat();
  return [...u32(inside.length + 8), ...new TextEncoder().encode(type), ...inside];
};
const buffer = (bytes: readonly number[]) => Uint8Array.from(bytes).buffer;
const zeros = (n: number) => Array.from({ length: n }, () => 0);

const track = (id: number, scale: number) =>
  box("trak", box("tkhd", zeros(12), u32(id)), box("mdia", box("mdhd", zeros(12), u32(scale))));
const opening = buffer([
  ...box("ftyp", zeros(4)),
  ...box("moov", track(1, 24_000), track(2, 48_000)),
]);
const run = (id: number, ...time: number[][]) =>
  box("traf", box("tfhd", zeros(4), u32(id)), box("tfdt", ...time));

test("an MP4 piece starts where its first track does", () => {
  const wide = (n: number) => [[1, 0, 0, 0], u32(Math.floor(n / 2 ** 32)), u32(n % 2 ** 32)];
  // The sound of a real film: a little ahead of its picture.
  const piece = buffer([
    ...box("sidx", zeros(8)),
    ...box("moof", run(1, ...wide(75_946_632)), run(2, ...wide(151_888_640))),
    ...box("mdat", zeros(64)),
    ...box("moof", run(1, zeros(4), u32(0))),
  ]);
  expect(PieceTime.of(piece, opening)).toBeCloseTo(3154.3467, 3);
  const old = buffer(box("moof", run(1, zeros(4), u32(24_000 * 25))));
  expect(PieceTime.of(old, opening)).toBe(15);
});

/** A time as a packet holds it. */
const stamp = (n: number) => [
  0x21 | (Math.floor(n / 2 ** 30) << 1),
  Math.floor(n / 2 ** 22) & 255,
  1 | ((Math.floor(n / 2 ** 15) & 127) << 1),
  Math.floor(n / 2 ** 7) & 255,
  1 | ((n % 128) << 1),
];

/** One packet that begins a picture or sound at `pts`, decoded at `dts`, both in 1/90000 s. */
function packet(id: number, pts: number, dts?: number): number[] {
  const times = [...stamp(pts), ...(dts === undefined ? [] : stamp(dts))];
  const pes = [0, 0, 1, 0xe0, 0, 0, 0x80, dts === undefined ? 0x80 : 0xc0, times.length, ...times];
  const spare = 188 - 5 - pes.length;
  return [0x47, 0x40 | (id >> 8), id & 255, 0x30, spare, ...zeros(spare), ...pes].slice(0, 188);
}

const at = (seconds: number) => Math.round(seconds * 90_000);

test("an MPEG-TS piece starts where its first track is decoded", () => {
  const table = [0x47, 0x40, 0, 0x10, 0, 0, 0xb0, ...zeros(181)];
  const pieces = [
    [...table, ...packet(256, at(4206.1), at(4206)), ...packet(257, at(4205.98))],
    // Late enough for the time to need all of its 33 bits.
    [...table, ...packet(256, at(50_010.1), at(50_010)), ...packet(256, at(50_009))],
  ].map((bytes) => PieceTime.of(buffer(bytes), undefined));
  expect(pieces[0]).toBeCloseTo(4195.98, 3);
  expect(pieces[1]).toBeCloseTo(50_000, 3);
});

test("a piece without a time in it says nothing", () => {
  for (const bytes of [
    [],
    [1, 2, 3],
    zeros(400),
    [0x47, ...zeros(187)],
    box("moof", run(9, zeros(4), u32(1))),
  ]) {
    expect(PieceTime.of(buffer(bytes), undefined)).toBeUndefined();
    expect(PieceTime.of(buffer(bytes), opening)).toBeUndefined();
  }
});
