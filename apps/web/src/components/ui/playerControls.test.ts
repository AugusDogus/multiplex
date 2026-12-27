import { expect, test } from "bun:test";
import { SeekRange } from "./seekRange";
import { Volume } from "./volume";

const ranges = (...spans: readonly (readonly [number, number])[]) => ({
  length: spans.length,
  start: (i: number) => spans[i]?.[0] ?? Number.NaN,
  end: (i: number) => spans[i]?.[1] ?? Number.NaN,
});

test("a channel goes back to what the server still has, and forward to the live edge", () => {
  const range = SeekRange.live(ranges([100, 700]), 690);
  expect(range).toEqual({ start: 100, end: 690 });
  expect(SeekRange.skips(range, 690)).toEqual({ back: true, forward: false });
  expect(SeekRange.skips(range, 400)).toEqual({ back: true, forward: true });
  expect(SeekRange.skips(range, 101)).toEqual({ back: false, forward: true });
});

test("a live end that moves in long segments does not count as being behind", () => {
  const range = { start: 0, end: 100 };
  expect(SeekRange.skips(range, 94, 8).forward).toBe(false);
  expect(SeekRange.skips(range, 90, 8).forward).toBe(true);
});

test("a channel that has not loaded goes nowhere, and Safari's own edge is used as it is", () => {
  expect(SeekRange.live(ranges(), undefined)).toBeUndefined();
  expect(SeekRange.skips(undefined, 0)).toEqual({ back: false, forward: false });
  expect(SeekRange.live(ranges([5, 50]), undefined)).toEqual({ start: 5, end: 50 });
});

const wheel = (deltaY: number, deltaMode = 0) => ({ deltaY, deltaMode });

test("a wheel notch up is a tenth louder, and stops at the ends", () => {
  expect(Volume.scrolled({ level: 0.5, muted: false }, wheel(-100))).toBe(0.6);
  expect(Volume.scrolled({ level: 0.3, muted: false }, wheel(120))).toBe(0.2);
  expect(Volume.scrolled({ level: 0.5, muted: false }, wheel(-3, 1))).toBe(0.6);
  expect(Volume.scrolled({ level: 0.95, muted: false }, wheel(-100))).toBe(1);
  expect(Volume.scrolled({ level: 0.05, muted: false }, wheel(100))).toBe(0);
});

test("a trackpad turns it a little at a time, and a muted player starts from silence", () => {
  expect(Volume.scrolled({ level: 0.5, muted: false }, wheel(-10))).toBe(0.51);
  expect(Volume.scrolled({ level: 0.8, muted: true }, wheel(-100))).toBe(0.1);
});
