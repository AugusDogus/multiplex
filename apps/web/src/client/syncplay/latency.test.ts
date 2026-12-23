import { expect, test } from "bun:test";
import { Latency } from "./latency";

test("a frame's age is half the round trip, plus what the server does not see", () => {
  const ping = { latencyCalculation: 1, clientLatencyCalculation: 10, serverRtt: 0.1 };
  const even = Latency.measure(Latency.none, ping, 10_100);
  expect(even.forwardMs).toBeCloseTo(50);
  expect(Latency.measure(Latency.none, ping, 10_200).forwardMs).toBeCloseTo(200);
  expect(Latency.answer(even, ping)).toEqual({ ...ping, clientRtt: 0.1 });
});

test("a missing, future or ancient stamp measures nothing", () => {
  const ping = { clientLatencyCalculation: 10, serverRtt: 0.1 };
  expect(Latency.measure(Latency.none, { serverRtt: 0.1 }, 10_100)).toEqual(Latency.none);
  expect(Latency.measure(Latency.none, ping, 9_000)).toEqual(Latency.none);
  expect(Latency.measure(Latency.none, ping, 80_000)).toEqual(Latency.none);
  expect(Latency.answer(Latency.none, ping)).toBe(ping);
});
