import type { Schema as S } from "effect";

type Ping = Readonly<Record<string, typeof S.Json.Type>>;

/** Network delay to the SyncPlay server, measured from the pings both sides stamp. Milliseconds. */
export type Latency = {
  /** The last round trip; the server needs it to judge its own delay. */
  readonly roundTripMs: number;
  readonly averageMs: number;
  /** How old a frame is by the time it arrives. */
  readonly forwardMs: number;
};

const averageWeight = 0.85;
/** A longer round trip is a clock change or a stale stamp, not a network. */
const maxRoundTripMs = 60_000;

const seconds = (ping: Ping, key: string) => {
  const value = ping[key];
  return typeof value === "number" && value >= 0 ? value : undefined;
};

export const Latency = {
  none: { roundTripMs: 0, averageMs: 0, forwardMs: 0 } satisfies Latency,

  /** SyncPlay's own estimate: half the average round trip, plus any extra the server does not see. */
  measure: (latency: Latency, ping: Ping, nowMs: number): Latency => {
    const sent = seconds(ping, "clientLatencyCalculation");
    const server = seconds(ping, "serverRtt");
    if (!sent || server === undefined) return latency;
    const roundTripMs = nowMs - sent * 1000;
    if (roundTripMs < 0 || roundTripMs > maxRoundTripMs) return latency;
    const averageMs =
      latency.averageMs === 0
        ? roundTripMs
        : latency.averageMs * averageWeight + roundTripMs * (1 - averageWeight);
    return {
      roundTripMs,
      averageMs,
      forwardMs: averageMs / 2 + Math.max(0, roundTripMs - server * 1000),
    };
  },

  /** The server's ping to echo, with our round trip once there is one. */
  answer: (latency: Latency, ping: Ping): Ping =>
    latency.roundTripMs === 0 ? ping : { ...ping, clientRtt: latency.roundTripMs / 1000 },
} as const;
