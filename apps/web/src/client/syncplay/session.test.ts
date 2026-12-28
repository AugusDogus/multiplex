import { afterEach, expect, test } from "bun:test";
import { startFaultProxy } from "@multiplex/emulate";
import { Effect, Result } from "effect";
import { Arbiter, type ArbiterAction, Drift } from "./arbiter";
import { connectSyncPlay, type SyncPlayEvent } from "./session";

type Peer = { readonly url: URL; readonly received: unknown[]; send: (frame: unknown) => void };

const cleanups: (() => void)[] = [];
afterEach(() => {
  for (const cleanup of cleanups.splice(0)) cleanup();
});

/**
 * A bare SyncPlay server that answers Hello with `room.state` (initially `initial`), answers
 * Ping with Pong, and exposes the connected peers and how many sockets it saw close.
 */
function serve(initial: unknown) {
  const peers: Peer[] = [];
  const room = { state: initial, closes: 0 };
  const server = Bun.serve<{ url: URL }>({
    port: 0,
    fetch: (req, srv) =>
      srv.upgrade(req, { data: { url: new URL(req.url) } })
        ? undefined
        : new Response("no", { status: 400 }),
    websocket: {
      open: (ws) => {
        peers.push({
          url: ws.data.url,
          received: [],
          send: (frame) => ws.send(JSON.stringify(frame)),
        });
      },
      message: (ws, raw) => {
        const peer = peers.find((p) => p.url === ws.data.url);
        const frame: unknown = JSON.parse(String(raw));
        peer?.received.push(frame);
        if (typeof frame !== "object" || frame === null) return;
        if ("Hello" in frame) {
          ws.send(JSON.stringify(frame));
          ws.send(JSON.stringify(room.state));
        }
        if ("Ping" in frame) ws.send(JSON.stringify({ Pong: frame.Ping }));
      },
      close: () => {
        room.closes += 1;
      },
    },
  });
  cleanups.push(() => server.stop(true));
  const port = tcpPort(server);
  return { url: `ws://127.0.0.1:${port}/ws`, port, peers, room };
}

function tcpPort(server: { readonly port: number | undefined }) {
  if (server.port === undefined) throw new Error("test server is not listening on TCP");
  return server.port;
}

/** The same server reached through a fault proxy. */
function serveThroughProxy(initial: unknown) {
  const direct = serve(initial);
  const proxy = startFaultProxy({ targetHost: "127.0.0.1", targetPort: direct.port });
  cleanups.push(() => proxy.stop());
  return { ...direct, proxy, url: `ws://127.0.0.1:${proxy.port}/ws` };
}

const tick = (position: number, counters: object, paused = false) => ({
  State: {
    playstate: { paused, position, setBy: "bob" },
    ignoringOnTheFly: counters,
    ping: { latencyCalculation: 1 },
  },
});

/** Waits until `done` holds, however busy the computer is; says what never came if it does not. */
async function until(what: string, done: () => boolean) {
  const deadline = Date.now() + 4000;
  while (!done()) {
    if (Date.now() > deadline) throw new Error(`${what} never came`);
    // oxlint-disable-next-line no-await-in-loop
    await Bun.sleep(1);
  }
}

/**
 * Waits until the session has taken in, and answered, all that `peer` sent it. Frames are handled
 * in order, so once the answer to a last Ping is back, no earlier answer can still be on its way.
 */
async function caughtUp(peer: Peer | undefined) {
  if (peer === undefined) throw new Error("nobody connected");
  const pongs = () => peer.received.filter(isPong).length;
  const before = pongs();
  peer.send({ Ping: { ts: 1 } });
  await until("the answer to the last Ping", () => pongs() > before);
}

const isPing = (f: unknown) => typeof f === "object" && f !== null && "Ping" in f;
const isPong = (f: unknown) => typeof f === "object" && f !== null && "Pong" in f;

test("live sockets omit the Plex token and a counter-only playing State is authoritative", async () => {
  const { url, peers } = serve(tick(75, {}));
  const sync = await Effect.runPromise(connectSyncPlay({ url, room: "r", username: "alice" }));
  expect(peers[0]?.url.searchParams.has("X-Plex-Token")).toBe(false);
  expect(sync.state().commandId).toBe(0);
  expect(sync.hasAuthoritativeState()).toBe(true);
  sync.close();
});

test("a fresh counter-only room at 0s stays in the lobby", async () => {
  const { url } = serve(tick(0, {}, true));
  const sync = await Effect.runPromise(connectSyncPlay({ url, room: "r", username: "alice" }));
  expect(sync.hasAuthoritativeState()).toBe(false);
  sync.close();
});

test("ordinary counter-only heartbeats get a State reply with ping", async () => {
  const { url, peers } = serve(tick(10, {}));
  const sync = await Effect.runPromise(connectSyncPlay({ url, room: "r", username: "alice" }));
  await caughtUp(peers[0]);
  const replies = peers[0]?.received.filter(
    (f) => typeof f === "object" && f !== null && "State" in f,
  );
  expect(replies).toEqual([
    {
      State: {
        playstate: { paused: false, position: 10, doSeek: false },
        ignoringOnTheFly: { client: 0, server: 0 },
        ping: { latencyCalculation: 1, clientLatencyCalculation: expect.any(Number) },
      },
    },
  ]);
  sync.close();
});

const answer = async (localPositionMs: number) => {
  const { url, peers } = serve(tick(10, {}));
  const sync = await Effect.runPromise(
    connectSyncPlay({
      url,
      room: "r",
      username: "alice",
      localPositionMs: () => localPositionMs,
    }),
  );
  await caughtUp(peers[0]);
  sync.close();
  return peers[0]?.received.find((f) => typeof f === "object" && f !== null && "State" in f);
};

test("heartbeats are answered with where the player really is, unless it is far off", async () => {
  // Echoing the server's own 10 s would run the whole room fast.
  expect(await answer(9_880)).toMatchObject({ State: { playstate: { position: 9.88 } } });
  // Still loading: catch up without pulling everyone back.
  expect(await answer(0)).toMatchObject({ State: { playstate: { position: 10 } } });
});

test("a counter-only client ack confirms only the claim it names", async () => {
  const { url, peers } = serve(tick(10, {}));
  const sync = await Effect.runPromise(connectSyncPlay({ url, room: "r", username: "alice" }));
  await Effect.runPromise(sync.seek(20_000));
  await Effect.runPromise(sync.seek(30_000));
  expect(sync.state()).toMatchObject({ commandId: 2, authority: { kind: "Claimed" } });
  peers[0]?.send(tick(20, { client: 1 }));
  await caughtUp(peers[0]);
  expect(sync.state()).toMatchObject({ commandId: 2, authority: { kind: "Claimed" } });
  peers[0]?.send(tick(30, { client: 2 }));
  await caughtUp(peers[0]);
  expect(sync.state()).toMatchObject({ commandId: 2, authority: { kind: "Confirmed" } });
  sync.close();
});

test("emulator sockets carry the token", async () => {
  const { url, peers } = serve(tick(0, {}, true));
  const sync = await Effect.runPromise(
    connectSyncPlay({ url, token: "t", room: "r", username: "alice" }),
  );
  expect(peers[0]?.url.searchParams.get("X-Plex-Token")).toBe("t");
  sync.close();
});

test("unacknowledged claims roll back on disconnect so replayed room state applies on reconnect", async () => {
  const { url } = serve({
    State: {
      commandId: 1,
      playstate: { paused: true, position: 15, setBy: "alice" },
    },
  });
  const sync = await Effect.runPromise(connectSyncPlay({ url, room: "r", username: "bob" }));
  expect(sync.state()).toMatchObject({
    commandId: 1,
    positionMs: 15_000,
    authority: { kind: "Confirmed" },
  });
  await Effect.runPromise(sync.seek(60_000));
  expect(sync.state()).toMatchObject({
    commandId: 2,
    positionMs: 60_000,
    authority: { kind: "Claimed" },
  });
  await Effect.runPromise(sync.reconnect());
  expect(sync.state()).toMatchObject({
    commandId: 1,
    positionMs: 15_000,
    paused: true,
    authority: { kind: "Confirmed" },
  });
  sync.close();
});

const command = (commandId: number, position: number, paused: boolean, setBy: string) => ({
  State: { commandId, playstate: { paused, position, setBy } },
});

test("liveness pings an idle link and a Pong keeps it open", async () => {
  const { url, peers } = serveThroughProxy(command(1, 15, true, "bob"));
  const sync = await Effect.runPromise(
    connectSyncPlay({
      url,
      room: "r",
      username: "alice",
      // Long, so that a busy computer cannot miss it: only a Pong starts the next idle wait.
      liveness: { idlePingMs: 30, pongTimeoutMs: 60_000 },
    }),
  );
  await until("a third ping", () => (peers[0]?.received.filter(isPing).length ?? 0) >= 3);
  expect(sync.isOpen()).toBe(true);
  sync.close();
});

test("a silent blackhole is detected without FIN or RST, the claim sent into it rolls back, and reconnect snaps to the room", async () => {
  const { url, proxy, room } = serveThroughProxy(command(1, 15, true, "bob"));
  const sync = await Effect.runPromise(
    connectSyncPlay({
      url,
      room: "r",
      username: "alice",
      liveness: { idlePingMs: 40, pongTimeoutMs: 400 },
    }),
  );
  const closes: Extract<SyncPlayEvent, { kind: "Closed" }>[] = [];
  sync.subscribe((event) => {
    if (event.kind === "Closed") closes.push(event);
  });
  expect(Result.isSuccess(proxy.setFault({ blackhole: true }))).toBe(true);
  // Alice seeks into the void: the server never sees it and never acknowledges it.
  await Effect.runPromise(sync.seek(60_000));
  expect(sync.state()).toMatchObject({ commandId: 2, authority: { kind: "Claimed" } });
  await Effect.runPromise(sync.waitUntil("heartbeat timeout", () => !sync.isOpen(), 4000));
  expect(closes).toEqual([{ kind: "Closed", code: 4000, reason: "Heartbeat timeout" }]);
  expect(sync.state()).toMatchObject({
    commandId: 1,
    positionMs: 15_000,
    authority: { kind: "Confirmed" },
  });
  // Nothing crossed the proxy either way: no FIN, no RST, the server still thinks alice is here.
  expect(room.closes).toBe(0);
  expect(proxy.stats()).toMatchObject({ resets: 0, active: 1 });
  expect(proxy.stats().dropped.outbound).toBeGreaterThan(0);
  // Meanwhile bob moved the room on.
  room.state = command(2, 42, false, "bob");
  proxy.clearFault();
  await Effect.runPromise(sync.reconnect());
  expect(sync.isOpen()).toBe(true);
  expect(sync.state()).toMatchObject({
    commandId: 2,
    positionMs: 42_000,
    paused: false,
    authority: { kind: "Confirmed" },
  });
  sync.close();
});

/**
 * A raw HTTP/1.1 GET that counts body bytes until the connection closes, so a segment cut off
 * mid-transfer still reports what arrived (fetch may discard a short body as an error).
 */
async function get(port: number, path: string) {
  const done = Promise.withResolvers<number>();
  const chunks: Uint8Array[] = [];
  await Bun.connect<undefined>({
    hostname: "127.0.0.1",
    port,
    socket: {
      open: (socket) => {
        socket.write(`GET ${path} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n`);
      },
      data: (_, chunk) => {
        chunks.push(chunk.slice());
      },
      close: () => {
        const all = Buffer.concat(chunks);
        const head = all.indexOf("\r\n\r\n");
        done.resolve(head < 0 ? 0 : all.byteLength - head - 4);
      },
    },
  });
  return done.promise;
}

/**
 * A simulated HLS player: segments of `segmentMs` media come from a server behind the fault
 * proxy, `bytesPerMs` bytes per media millisecond. The player only advances as far as it has
 * buffered, so a segment cut short mid-transfer leaves it stalled behind the room.
 */
async function player(segmentMs: number, bytesPerMs: number) {
  const segment = new Uint8Array(segmentMs * bytesPerMs).fill(1);
  const server = Bun.serve({ port: 0, fetch: () => new Response(segment) });
  cleanups.push(() => server.stop(true));
  const proxy = startFaultProxy({ targetHost: "127.0.0.1", targetPort: tcpPort(server) });
  cleanups.push(() => proxy.stop());
  let headerBytes = 0;
  const self = {
    proxy,
    positionMs: 0,
    /** Stall the next segment after `mediaMs` of it has arrived, each chunk `delayMs` late. */
    stallAfter(mediaMs: number, delayMs: number) {
      proxy.setFault({ truncateAfterBytes: headerBytes + mediaMs * bytesPerMs, delayMs });
    },
    /** Fetch the segment starting at `startMs`; resolves with how much media actually arrived. */
    async play(startMs: number) {
      const bytes = await get(proxy.port, "/seg.ts");
      const bufferedMs = Math.floor(bytes / bytesPerMs);
      self.positionMs = startMs + bufferedMs;
      return bufferedMs;
    },
    /** What the player does with the session's correction. */
    apply(action: ArbiterAction) {
      if (action.kind === "hard_seek") self.positionMs = action.positionMs;
      // A nudge closes the gap at `rate` within `nudgeDurationMs`; model it as converged.
      if (action.kind === "soft_nudge") self.positionMs += action.driftMs;
    },
  };
  // A clean fetch measures the HTTP response head, so a cut lands at an exact media offset.
  const { inbound } = proxy.stats().forwarded;
  await self.play(0);
  headerBytes = proxy.stats().forwarded.inbound - inbound - segment.byteLength;
  return self;
}

test("HLS mid-segment stalls nudge moderate drift, hard-seek large drift, then re-converge", async () => {
  const { url, peers } = serve(command(1, 10, false, "bob"));
  const hls = await player(4000, 10);
  hls.positionMs = 10_000;
  const sync = await Effect.runPromise(
    connectSyncPlay({
      url,
      room: "r",
      username: "alice",
      liveness: "off",
      localPositionMs: () => hls.positionMs,
    }),
  );
  const actions: ArbiterAction[] = [];
  sync.subscribe((event) => {
    if (event.kind === "Playback" && event.setBy === "bob") actions.push(event.step.action);
  });
  /** The room heartbeats at `positionSec`; resolves with the session's correction. */
  async function beat(positionSec: number) {
    const before = actions.length;
    peers[0]?.send(command(1, positionSec, false, "bob"));
    await Effect.runPromise(sync.waitUntil("heartbeat", () => actions.length > before, 1000));
    const action = actions[before];
    if (!action) throw new Error("heartbeat produced no correction");
    hls.apply(action);
    return action;
  }

  // Segment [10s, 14s) is cut 200ms short and arrives slowly: a brief rebuffer.
  hls.stallAfter(3800, 5);
  expect(await hls.play(10_000)).toBe(3800);
  const nudge = await beat(14);
  expect(nudge).toMatchObject({ kind: "soft_nudge", driftMs: 200 });
  if (nudge.kind !== "soft_nudge") throw new Error("expected a soft nudge");
  expect(nudge.rate).toBeGreaterThan(1);
  expect(nudge.rate).toBeGreaterThanOrEqual(Drift.minRate);
  expect(nudge.rate).toBeLessThanOrEqual(Drift.maxRate);
  expect(Arbiter.nudgeDurationMs(nudge)).toBeGreaterThan(0);

  // Segment [14s, 18s) dies after 800ms of media: a long stall, too far to nudge.
  hls.stallAfter(800, 5);
  expect(await hls.play(14_000)).toBe(800);
  expect(await beat(18)).toEqual({ kind: "hard_seek", driftMs: 3200, positionMs: 18_000 });

  // The network recovers: segment [18s, 22s) arrives whole and the player stays in sync.
  hls.proxy.clearFault();
  expect(await hls.play(18_000)).toBe(4000);
  expect(await beat(22)).toEqual({ kind: "none" });
  expect(hls.proxy.stats().truncated).toBe(2);
  sync.close();
});
