import { Result, Schema as S } from "effect";

/** SyncPlay 1.6.4 frames as `together.plex.tv` / `syncplay.plex.tv` speak them. Positions are seconds. */
export const protocolVersion = "1.6.4";

const count = S.Int.check(S.isGreaterThanOrEqualTo(0));
const social = {
  id: S.String,
  userId: S.optionalKey(S.NullOr(count)),
  username: S.optionalKey(S.String),
  author: S.optionalKey(S.String),
  sentAtMs: S.optionalKey(S.Finite),
};

const Inbound = S.Union([
  S.Struct({
    Hello: S.Struct({ version: S.String, username: S.String, room: S.Struct({ name: S.String }) }),
  }),
  S.Struct({
    State: S.Struct({
      /** Multiplex/emulator extension; live `syncplay.plex.tv` sends counter-only frames. */
      commandId: S.optionalKey(count),
      playstate: S.Struct({
        paused: S.Boolean,
        position: S.Finite,
        doSeek: S.optionalKey(S.Boolean),
        setBy: S.optionalKey(S.NullOr(S.String)),
      }),
      ignoringOnTheFly: S.optionalKey(
        S.Struct({ client: S.optionalKey(count), server: S.optionalKey(count) }),
      ),
      ping: S.optionalKey(S.Record(S.String, S.Json)),
    }),
  }),
  S.Struct({
    Set: S.Struct({
      user: S.optionalKey(
        S.Record(
          S.String,
          S.Struct({
            event: S.optionalKey(
              S.Struct({ joined: S.optionalKey(S.Boolean), left: S.optionalKey(S.Boolean) }),
            ),
          }),
        ),
      ),
      ready: S.optionalKey(S.Struct({ username: S.String, isReady: S.NullOr(S.Boolean) })),
    }),
  }),
  S.Struct({
    List: S.Record(
      S.String,
      S.Record(S.String, S.Struct({ isReady: S.optionalKey(S.NullOr(S.Boolean)) })),
    ),
  }),
  S.Struct({ Chat: S.Struct({ ...social, body: S.String }) }),
  S.Struct({ Reaction: S.Struct({ ...social, emoji: S.String }) }),
  S.Struct({ Pong: S.Json }),
  S.Struct({ Ping: S.Json }),
  S.Struct({ Error: S.Json }),
]);
export type Inbound = typeof Inbound.Type;

const decode = S.decodeUnknownResult(S.fromJsonString(Inbound));

export const Frames = {
  decode: (raw: string): Result.Result<Inbound, string> =>
    Result.mapError(decode(raw), (e) => e.message),

  hello: (username: string, room: string) =>
    JSON.stringify({ Hello: { version: protocolVersion, username, room: { name: room } } }),

  state: (commandId: number, paused: boolean, positionMs: number, doSeek: boolean) =>
    JSON.stringify({
      State: {
        commandId,
        playstate: { paused, position: positionMs / 1000, doSeek },
        ignoringOnTheFly: { client: commandId },
        ping: { clientLatencyCalculation: Date.now() / 1000 },
      },
    }),

  ready: (isReady: boolean) => JSON.stringify({ Set: { ready: { isReady } } }),
  list: () => JSON.stringify({ List: {} }),
  chat: (id: string, body: string) => JSON.stringify({ Chat: { id, body, sentAtMs: Date.now() } }),
  reaction: (id: string, emoji: string) =>
    JSON.stringify({ Reaction: { id, emoji, sentAtMs: Date.now() } }),
  ping: (value: number) => JSON.stringify({ Ping: value }),
  pong: (value: unknown) => JSON.stringify({ Pong: value }),
  /**
   * Reply to a counter-only heartbeat or server change: echoes the server counter (0 for a plain
   * tick) and carries a ping so the server keeps measuring latency, as Plex clients do.
   */
  serverAck: (
    server: number,
    paused: boolean,
    positionMs: number,
    ping: Readonly<Record<string, typeof S.Json.Type>> = {},
  ) =>
    JSON.stringify({
      State: {
        playstate: { paused, position: positionMs / 1000, doSeek: false },
        ignoringOnTheFly: { client: 0, server },
        ping: { ...ping, clientLatencyCalculation: Date.now() / 1000 },
      },
    }),
} as const;
