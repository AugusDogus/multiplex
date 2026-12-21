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
