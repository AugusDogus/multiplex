import { describe, expect, test } from "bun:test";
import { BufferReadiness, type BufferSnapshot } from "./readiness";

const flowing = { waiting: false, stalled: false, seeking: false };
const at = (snapshot: Partial<BufferSnapshot>): BufferSnapshot => ({
  readyState: 3,
  currentTime: 100,
  duration: 7260,
  bufferedEnd: 100,
  ...snapshot,
});

describe("BufferReadiness", () => {
  test("a player that seeks or waits for data is nowhere a room could correct", () => {
    const playing = { seeking: false, readyState: 4, ended: false, currentTime: 12.5 };
    const measured = (change: Partial<typeof playing>) =>
      BufferReadiness.measuredPositionMs({ ...playing, ...change });
    expect(measured({})).toBe(12_500);
    expect(measured({ seeking: true })).toBeUndefined();
    expect(measured({ readyState: 2 })).toBeUndefined();
    // At its end a video has no more data to come, and is not loading.
    expect(measured({ readyState: 2, ended: true })).toBe(12_500);
  });

  test("HAVE_ENOUGH_DATA is ready while playback flows", () => {
    expect(BufferReadiness.of(at({ readyState: 4 }), flowing)).toBe(true);
  });

  test("HAVE_FUTURE_DATA needs ten buffered seconds ahead, or the buffer to reach the end", () => {
    expect(BufferReadiness.of(at({ bufferedEnd: 109.9 }), flowing)).toBe(false);
    expect(BufferReadiness.of(at({ bufferedEnd: 110 }), flowing)).toBe(true);
    expect(BufferReadiness.of(at({ currentTime: 7255, bufferedEnd: 7258 }), flowing)).toBe(true);
    expect(BufferReadiness.of(at({ currentTime: 7250, bufferedEnd: 7257 }), flowing)).toBe(false);
  });

  test("a live stream (infinite duration) relies on buffer ahead alone", () => {
    expect(BufferReadiness.of(at({ duration: Infinity, bufferedEnd: 105 }), flowing)).toBe(false);
    expect(BufferReadiness.of(at({ duration: Infinity, bufferedEnd: 115 }), flowing)).toBe(true);
  });

  test("below HAVE_FUTURE_DATA is never ready, however much is buffered", () => {
    expect(BufferReadiness.of(at({ readyState: 2, bufferedEnd: 200 }), flowing)).toBe(false);
    expect(BufferReadiness.of(at({ readyState: 0, bufferedEnd: 0 }), flowing)).toBe(false);
  });

  test("waiting, stalled or seeking is never ready, even with enough data", () => {
    const enough = at({ readyState: 4, bufferedEnd: 200 });
    expect(BufferReadiness.of(enough, BufferReadiness.loading)).toBe(false);
    expect(BufferReadiness.of(enough, { ...flowing, waiting: true })).toBe(false);
    expect(BufferReadiness.of(enough, { ...flowing, stalled: true })).toBe(false);
    expect(BufferReadiness.of(enough, { ...flowing, seeking: true })).toBe(false);
  });
});
