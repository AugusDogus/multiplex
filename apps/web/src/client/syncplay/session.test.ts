import { afterEach, expect, test } from "bun:test";
import { Effect } from "effect";
import { connectSyncPlay } from "./session";

type Peer = { readonly url: URL; readonly received: unknown[]; send: (frame: unknown) => void };

let stop: (() => void) | undefined;
afterEach(() => stop?.());

/** A bare SyncPlay server that answers Hello with `initial` and exposes the connected peer. */
function serve(initial: unknown) {
  const peers: Peer[] = [];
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
        if (typeof frame === "object" && frame !== null && "Hello" in frame) {
          ws.send(JSON.stringify(frame));
          ws.send(JSON.stringify(initial));
        }
      },
    },
  });
  stop = () => server.stop(true);
  return { url: `ws://127.0.0.1:${server.port}/ws`, peers };
}

const tick = (position: number, counters: object, paused = false) => ({
  State: {
    playstate: { paused, position, setBy: "bob" },
    ignoringOnTheFly: counters,
    ping: { latencyCalculation: 1 },
  },
});

const settle = () => new Promise((resolve) => setTimeout(resolve, 30));

test("live sockets omit the Plex token and a counter-only playing State is authoritative", async () => {
  const { url, peers } = serve(tick(75, {}));
  const sync = await Effect.runPromise(
    connectSyncPlay({ url, room: "r", username: "alice", chatMax: 8 }),
  );
  expect(peers[0]?.url.searchParams.has("X-Plex-Token")).toBe(false);
  expect(sync.state().commandId).toBe(0);
  expect(sync.hasAuthoritativeState()).toBe(true);
  sync.close();
});

test("a fresh counter-only room at 0s stays in the lobby", async () => {
  const { url } = serve(tick(0, {}, true));
  const sync = await Effect.runPromise(
    connectSyncPlay({ url, room: "r", username: "alice", chatMax: 8 }),
  );
  expect(sync.hasAuthoritativeState()).toBe(false);
  sync.close();
});

test("ordinary counter-only heartbeats get a State reply with ping", async () => {
  const { url, peers } = serve(tick(10, {}));
  const sync = await Effect.runPromise(
    connectSyncPlay({ url, room: "r", username: "alice", chatMax: 8 }),
  );
  await settle();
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

test("a counter-only client ack confirms only the claim it names", async () => {
  const { url, peers } = serve(tick(10, {}));
  const sync = await Effect.runPromise(
    connectSyncPlay({ url, room: "r", username: "alice", chatMax: 8 }),
  );
  await Effect.runPromise(sync.seek(20_000));
  await Effect.runPromise(sync.seek(30_000));
  expect(sync.state()).toMatchObject({ commandId: 2, authority: { kind: "Claimed" } });
  peers[0]?.send(tick(20, { client: 1 }));
  await settle();
  expect(sync.state()).toMatchObject({ commandId: 2, authority: { kind: "Claimed" } });
  peers[0]?.send(tick(30, { client: 2 }));
  await settle();
  expect(sync.state()).toMatchObject({ commandId: 2, authority: { kind: "Confirmed" } });
  sync.close();
});

test("emulator sockets carry the token", async () => {
  const { url, peers } = serve(tick(0, {}, true));
  const sync = await Effect.runPromise(
    connectSyncPlay({ url, token: "t", room: "r", username: "alice", chatMax: 8 }),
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
  const sync = await Effect.runPromise(
    connectSyncPlay({ url, room: "r", username: "bob", chatMax: 8 }),
  );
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
