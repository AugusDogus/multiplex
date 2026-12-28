import { afterEach, expect, test } from "bun:test";
import { Effect, Schema as S } from "effect";
import raw from "../../../../../spec/conformance/room.vectors.json";
import { connectSyncPlay, Liveness } from "./session";

const Room = S.Struct({
  commandId: S.Int,
  authority: S.Literals(["confirmed", "claimed"]),
  paused: S.Boolean,
  positionMs: S.Finite,
});
const ServerState = S.Struct({
  kind: S.Literal("server_state"),
  nowMs: S.Finite,
  playerMs: S.NullOr(S.Finite),
  frame: S.Json,
  answer: S.Struct({
    server: S.Int,
    paused: S.Boolean,
    positionMs: S.Finite,
    clientRttMs: S.optionalKey(S.Finite),
  }),
  room: Room,
});
const Vectors = S.Struct({
  silentLink: S.Struct({ probeAfterMs: S.Finite }),
  roomVectors: S.NonEmptyArray(
    S.Struct({
      id: S.String,
      steps: S.TupleWithRest(S.Tuple([ServerState]), [
        S.Union([
          ServerState,
          S.Struct({
            kind: S.Literal("local_seek"),
            nowMs: S.Finite,
            positionMs: S.Finite,
            room: Room,
          }),
          S.Struct({ kind: S.Literal("socket_lost"), nowMs: S.Finite, room: Room }),
        ]),
      ]),
    }),
  ),
});
const spec = S.decodeUnknownSync(Vectors)(raw);

const Answer = S.Struct({
  State: S.Struct({
    playstate: S.Struct({ position: S.Finite, paused: S.Boolean }),
    ignoringOnTheFly: S.Struct({ client: S.Literal(0), server: S.Int }),
    ping: S.Struct({ clientRtt: S.optionalKey(S.Finite) }),
  }),
});
const isAnswer = S.is(Answer);

const cleanups: (() => void)[] = [];
afterEach(() => {
  for (const cleanup of cleanups.splice(0)) cleanup();
});

/** A server that says only what a case tells it to. `heard` waits until the client has read it all. */
function serve(first: unknown) {
  const received: unknown[] = [];
  let peer: Bun.ServerWebSocket<undefined> | undefined;
  let pong: (() => void) | undefined;
  const server = Bun.serve({
    port: 0,
    fetch: (req, srv) => (srv.upgrade(req) ? undefined : new Response("no", { status: 400 })),
    websocket: {
      message: (ws, text) => {
        const frame: unknown = JSON.parse(String(text));
        if (typeof frame !== "object" || frame === null) return;
        if ("Pong" in frame) return pong?.();
        received.push(frame);
        if (!("Hello" in frame)) return;
        peer = ws;
        ws.send(JSON.stringify(frame));
        ws.send(JSON.stringify(first));
      },
    },
  });
  cleanups.push(() => server.stop(true));
  return {
    url: `ws://127.0.0.1:${server.port}/ws`,
    send: (frame: unknown) => peer?.send(JSON.stringify(frame)),
    drop: () => peer?.terminate(),
    /** Frames keep their order, so the Pong comes after every answer. */
    heard: async () => {
      const { promise, resolve } = Promise.withResolvers<void>();
      pong = resolve;
      peer?.send(JSON.stringify({ Ping: 1 }));
      await promise;
      return received.splice(0).filter(isAnswer);
    },
  };
}

test("a silent link is probed when the shared rule says so", () => {
  expect(spec.silentLink.probeAfterMs).toBe(Liveness.live.idlePingMs);
});

for (const vector of spec.roomVectors)
  test(vector.id, async () => {
    const [first] = vector.steps;
    let { nowMs, playerMs } = first;
    const server = serve(first.frame);
    const sync = await Effect.runPromise(
      connectSyncPlay({
        url: server.url,
        room: "room-1",
        username: "alice",
        now: () => nowMs,
        localPositionMs: () => playerMs ?? undefined,
        liveness: "off",
      }),
    );
    for (const [index, step] of vector.steps.entries()) {
      const at = `step ${index + 1}`;
      nowMs = step.nowMs;
      if (step.kind === "server_state") {
        playerMs = step.playerMs;
        if (index > 0) server.send(step.frame);
        // oxlint-disable-next-line no-await-in-loop
        const answers = await server.heard();
        expect(answers, at).toHaveLength(1);
        for (const { State } of answers) {
          const { positionMs, clientRttMs, ...rest } = step.answer;
          expect(
            { server: State.ignoringOnTheFly.server, paused: State.playstate.paused },
            at,
          ).toEqual(rest);
          expect(Math.abs(State.playstate.position * 1000 - positionMs), at).toBeLessThanOrEqual(1);
          if (clientRttMs === undefined) expect(State.ping.clientRtt, at).toBeUndefined();
          else expect((State.ping.clientRtt ?? 0) * 1000, at).toBeCloseTo(clientRttMs, 0);
        }
      } else if (step.kind === "local_seek") {
        // oxlint-disable-next-line no-await-in-loop
        await Effect.runPromise(sync.seek(step.positionMs));
      } else {
        const closed = Promise.withResolvers<void>();
        sync.subscribe((event) => event.kind === "Closed" && closed.resolve());
        server.drop();
        // oxlint-disable-next-line no-await-in-loop
        await closed.promise;
      }
      const { commandId, authority, paused, positionMs } = sync.state();
      const { positionMs: expectedMs, ...room } = step.room;
      expect(
        { commandId, authority: authority.kind === "Claimed" ? "claimed" : "confirmed", paused },
        at,
      ).toEqual(room);
      expect(Math.abs(positionMs - expectedMs), at).toBeLessThanOrEqual(1);
    }
    sync.close();
  });
