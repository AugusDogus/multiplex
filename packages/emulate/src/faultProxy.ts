import { Result, Schema as S } from "effect";

/**
 * Byte-level TCP fault proxy. Anything that speaks TCP to the emulator (HTTP, HLS, SyncPlay
 * WebSockets) from any client (Web, Desktop, Android, Apple, C11) can be pointed at it, and a
 * test then degrades the link with a composable {@link FaultProfile}.
 *
 * Directions: `outbound` is client to target, `inbound` is target to client. Each direction is
 * one ordered {@link Pipe}: faults that discard bytes act when a chunk arrives, faults that shape
 * delivery (delay, jitter, truncation) act when it leaves, so delayed chunks never reorder.
 */

const millis = S.Int.check(S.isBetween({ minimum: 0, maximum: 60_000 }));

export const FaultProfile = S.Struct({
  /**
   * Accept bytes in both directions and forward none, and never pass on a FIN or RST: a silent
   * half-open link. A peer's close is held back until the blackhole lifts.
   */
  blackhole: S.optionalKey(S.Boolean),
  /** Discard client-to-target bytes. */
  dropOutbound: S.optionalKey(S.Boolean),
  /** Discard target-to-client bytes. */
  dropInbound: S.optionalKey(S.Boolean),
  /** Fixed latency added to every forwarded chunk. */
  delayMs: S.optionalKey(millis),
  /** Extra latency per chunk, uniform in `[0, jitterMs]` from the proxy's seeded generator. */
  jitterMs: S.optionalKey(millis),
  /**
   * Close the connection gracefully (FIN both ways) once either direction has delivered this
   * many bytes since the profile was set, for example a media segment cut off mid-transfer.
   */
  truncateAfterBytes: S.optionalKey(S.Int.check(S.isGreaterThanOrEqualTo(0))),
});
export type FaultProfile = typeof FaultProfile.Type;

const decodeProfile = S.decodeUnknownResult(FaultProfile, { onExcessProperty: "error" });

export class InvalidFaultProfile extends S.TaggedError<InvalidFaultProfile>()(
  "InvalidFaultProfile",
  { message: S.String },
) {}

export type FaultProxyOptions = {
  readonly targetHost: string;
  readonly targetPort: number;
  /** Port to listen on; `0` (the default) picks a free one. */
  readonly port?: number;
  /** Seed for jitter, so a run's delays repeat exactly. */
  readonly seed?: number;
};

type Direction = "outbound" | "inbound";
type PerDirection = { outbound: number; inbound: number };

export type FaultProxyStats = {
  /** Connections accepted since start. */
  readonly accepted: number;
  /** Connections with at least one side still open (blackholed links stay here). */
  readonly active: number;
  /** Bytes delivered to the far side. */
  readonly forwarded: Readonly<PerDirection>;
  /** Bytes swallowed by `blackhole` or `drop*`. */
  readonly dropped: Readonly<PerDirection>;
  /** Connections closed by `truncateAfterBytes`. */
  readonly truncated: number;
  /** Connections destroyed by `resetAll` or `stop`. */
  readonly resets: number;
};

type Wire = Bun.Socket<undefined>;

/** Ordered, backpressure-aware writes to a socket that may not be connected yet. */
function writer() {
  let socket: Wire | undefined;
  let queue: Uint8Array[] = [];
  let ending = false;
  let done = false;
  function flush() {
    if (!socket || done) return;
    for (let head = queue[0]; head; head = queue[0]) {
      const written = Math.max(0, socket.write(head));
      if (written < head.byteLength) {
        queue[0] = head.subarray(written);
        return;
      }
      queue.shift();
    }
    if (!ending) return;
    done = true;
    socket.end();
  }
  return {
    attach(next: Wire) {
      // Destroyed while still connecting: nothing else will ever close this socket.
      if (done) return void next.terminate();
      socket = next;
      flush();
    },
    write(chunk: Uint8Array) {
      if (ending) return;
      queue.push(chunk);
      flush();
    },
    end() {
      ending = true;
      flush();
    },
    drain: flush,
    destroy() {
      done = true;
      queue = [];
      socket?.terminate();
    },
  };
}
type Writer = ReturnType<typeof writer>;

type PipeContext = {
  readonly profile: () => FaultProfile;
  readonly delay: () => number;
  readonly stats: { forwarded: PerDirection; dropped: PerDirection };
  /** Called once this direction has delivered `truncateAfterBytes`. */
  readonly truncate: () => void;
};

/** One direction of a connection: applies the current profile to each chunk, in order. */
function pipe(direction: Direction, sink: Writer, ctx: PipeContext) {
  const timers = new Set<ReturnType<typeof setTimeout>>();
  let lastAt = 0;
  let delivered = 0;
  let heldEnd = false;
  const discards = (p: FaultProfile) =>
    p.blackhole === true || (direction === "outbound" ? p.dropOutbound : p.dropInbound) === true;
  /** Run `run` after this chunk's delay, never before anything scheduled earlier. */
  function schedule(run: () => void) {
    const now = Date.now();
    const at = Math.max(lastAt, now + ctx.delay());
    lastAt = at;
    if (at <= now && timers.size === 0) return run();
    const timer = setTimeout(() => {
      timers.delete(timer);
      run();
    }, at - now);
    timers.add(timer);
  }
  function deliver(chunk: Uint8Array) {
    const limit = ctx.profile().truncateAfterBytes;
    const room = limit === undefined ? chunk.byteLength : limit - delivered;
    const part = room < chunk.byteLength ? chunk.subarray(0, Math.max(0, room)) : chunk;
    if (part.byteLength > 0) sink.write(part);
    delivered += part.byteLength;
    ctx.stats.forwarded[direction] += part.byteLength;
    if (limit !== undefined && delivered >= limit) ctx.truncate();
  }
  return {
    push(chunk: Uint8Array) {
      if (discards(ctx.profile())) {
        ctx.stats.dropped[direction] += chunk.byteLength;
        return;
      }
      // Bun may reuse its read buffer; delayed chunks need their own copy.
      const copy = chunk.slice();
      schedule(() => deliver(copy));
    },
    /** The source closed: pass the close on after pending chunks, unless blackholed. */
    end() {
      if (ctx.profile().blackhole === true) heldEnd = true;
      else schedule(() => sink.end());
    },
    /** A new profile applies: truncation counts afresh and a held close may now pass. */
    reprofile() {
      delivered = 0;
      if (heldEnd && ctx.profile().blackhole !== true) {
        heldEnd = false;
        schedule(() => sink.end());
      }
    },
    cancel() {
      for (const timer of timers) clearTimeout(timer);
      timers.clear();
    },
  };
}
type Pipe = ReturnType<typeof pipe>;

type Connection = {
  readonly toTarget: Pipe;
  readonly toClient: Pipe;
  readonly client: Writer;
  readonly upstream: Writer;
  open: { client: boolean; upstream: boolean };
};

/** Mulberry32: tiny, seedable, good enough for test jitter. */
function random(seed: number) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

export function startFaultProxy(options: FaultProxyOptions) {
  let profile: FaultProfile = {};
  const roll = random(options.seed ?? 1);
  const connections = new Map<Wire, Connection>();
  const counters = {
    accepted: 0,
    truncated: 0,
    resets: 0,
    forwarded: { outbound: 0, inbound: 0 },
    dropped: { outbound: 0, inbound: 0 },
  };
  const delay = () => {
    const jitter = profile.jitterMs ?? 0;
    return (profile.delayMs ?? 0) + (jitter > 0 ? Math.floor(roll() * (jitter + 1)) : 0);
  };

  function settle(wire: Wire, conn: Connection) {
    if (conn.open.client || conn.open.upstream) return;
    conn.toTarget.cancel();
    conn.toClient.cancel();
    connections.delete(wire);
  }

  function destroy(conn: Connection) {
    conn.open = { client: false, upstream: false };
    conn.toTarget.cancel();
    conn.toClient.cancel();
    conn.client.destroy();
    conn.upstream.destroy();
    counters.resets += 1;
  }

  function accept(wire: Wire) {
    counters.accepted += 1;
    const client = writer();
    const upstream = writer();
    let truncated = false;
    const truncate = () => {
      if (truncated) return;
      truncated = true;
      counters.truncated += 1;
      conn.toTarget.cancel();
      conn.toClient.cancel();
      client.end();
      upstream.end();
    };
    const ctx = { profile: () => profile, delay, stats: counters, truncate };
    const conn: Connection = {
      toTarget: pipe("outbound", upstream, ctx),
      toClient: pipe("inbound", client, ctx),
      client,
      upstream,
      open: { client: true, upstream: true },
    };
    client.attach(wire);
    connections.set(wire, conn);
    const upstreamClosed = () => {
      if (!conn.open.upstream) return;
      conn.open.upstream = false;
      conn.toClient.end();
      settle(wire, conn);
    };
    Bun.connect<undefined>({
      hostname: options.targetHost,
      port: options.targetPort,
      socket: {
        data: (_, chunk) => conn.toClient.push(chunk),
        drain: () => upstream.drain(),
        close: upstreamClosed,
        error: () => undefined,
        connectError: upstreamClosed,
      },
    }).then((socket) => upstream.attach(socket), upstreamClosed);
  }

  const server = Bun.listen<undefined>({
    hostname: "127.0.0.1",
    port: options.port ?? 0,
    socket: {
      open: accept,
      data: (wire, chunk) => connections.get(wire)?.toTarget.push(chunk),
      drain: (wire) => connections.get(wire)?.client.drain(),
      close(wire) {
        const conn = connections.get(wire);
        if (!conn || !conn.open.client) return;
        conn.open.client = false;
        conn.toTarget.end();
        settle(wire, conn);
      },
      error: () => undefined,
    },
  });

  return {
    hostname: server.hostname,
    port: server.port,
    /** Replace the active profile; it applies to open and new connections alike. */
    setFault(next: FaultProfile): Result.Result<FaultProfile, InvalidFaultProfile> {
      const decoded = decodeProfile(next);
      if (Result.isFailure(decoded))
        return Result.fail(
          new InvalidFaultProfile({
            message: `Fault profile rejected, the previous profile stays active: ${decoded.failure.message}`,
          }),
        );
      profile = decoded.success;
      for (const conn of connections.values()) {
        conn.toTarget.reprofile();
        conn.toClient.reprofile();
      }
      return Result.succeed(profile);
    },
    /** Restore clean forwarding. Bytes swallowed while faulted stay lost. */
    clearFault() {
      profile = {};
      for (const conn of connections.values()) {
        conn.toTarget.reprofile();
        conn.toClient.reprofile();
      }
    },
    fault: (): FaultProfile => profile,
    stats: (): FaultProxyStats => ({
      accepted: counters.accepted,
      active: connections.size,
      forwarded: { ...counters.forwarded },
      dropped: { ...counters.dropped },
      truncated: counters.truncated,
      resets: counters.resets,
    }),
    /** Destroy every proxied connection at once (TCP RST; WebSockets see 1006). */
    resetAll() {
      for (const conn of connections.values()) destroy(conn);
      connections.clear();
    },
    stop() {
      for (const conn of connections.values()) destroy(conn);
      connections.clear();
      server.stop(true);
    },
  };
}

export type FaultProxy = ReturnType<typeof startFaultProxy>;
