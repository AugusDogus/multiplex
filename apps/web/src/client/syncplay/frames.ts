import { Result, Schema as S } from "effect";

/** SyncPlay 1.6.4 frames as `together.plex.tv` / `syncplay.plex.tv` speak them. Positions are seconds. */
const protocolVersion = "1.6.4";

const count = S.Int.check(S.isGreaterThanOrEqualTo(0));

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
  S.Struct({ Pong: S.Json }),
  S.Struct({ Ping: S.Json }),
  S.Struct({ Error: S.Json }),
]);
export type Inbound = typeof Inbound.Type;

const decode = S.decodeUnknownResult(S.fromJsonString(Inbound));

/**
 * Which SyncPlay server a session talks to. Live `syncplay.plex.tv` speaks plain SyncPlay 1.6.4
 * and answers `Ping`, `Pong` or a `State.commandId` with "Unknown command"; only the local
 * emulator understands those Multiplex extensions.
 */
export type SyncPlayWire = "Live" | "Emulator";

export const SyncPlayWire = {
  /** Live for `*.plex.tv` and `*.syncplay.plex.services`; any other host is the emulator. */
  fromUrl: (url: string): SyncPlayWire => {
    const host = URL.canParse(url) ? new URL(url).hostname.toLowerCase() : "";
    return host === "plex.tv" ||
      host.endsWith(".plex.tv") ||
      host.endsWith(".syncplay.plex.services")
      ? "Live"
      : "Emulator";
  },
} as const;

export const Frames = {
  decode: (raw: string): Result.Result<Inbound, string> =>
    Result.mapError(decode(raw), (e) => e.message),

  hello: (username: string, room: string) =>
    JSON.stringify({ Hello: { version: protocolVersion, username, room: { name: room } } }),

  /**
   * A local claim. The emulator also gets its `commandId`; live Plex counts with `client`. `answer`
   * makes it the acknowledgement of a server change too, see {@link Frames.serverAck}.
   */
  state: (
    wire: SyncPlayWire,
    commandId: number,
    paused: boolean,
    positionMs: number,
    doSeek: boolean,
    answer?: {
      readonly server: number;
      readonly ping: Readonly<Record<string, typeof S.Json.Type>>;
    },
  ) =>
    JSON.stringify({
      State: {
        ...(wire === "Emulator" ? { commandId } : {}),
        playstate: { paused, position: positionMs / 1000, doSeek },
        ignoringOnTheFly: { client: commandId, ...(answer && { server: answer.server }) },
        ping: { ...answer?.ping, clientLatencyCalculation: Date.now() / 1000 },
      },
    }),

  ready: (isReady: boolean) => JSON.stringify({ Set: { ready: { isReady } } }),
  list: () => JSON.stringify({ List: {} }),
  /** The room's item, as Plex clients announce it right after `Hello`. */
  file: (sourceUri: string) =>
    JSON.stringify({
      Set: { file: { name: JSON.stringify({ ads: { playing: false }, uri: sourceUri }) } },
    }),
  /**
   * Idle liveness probe. Live SyncPlay always answers `List` (and has no `Ping`), so the probe
   * there is a `List`; the emulator gets a `Ping` it answers with `Pong`.
   */
  probe: (wire: SyncPlayWire, now: number) =>
    wire === "Live" ? JSON.stringify({ List: {} }) : JSON.stringify({ Ping: now }),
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
