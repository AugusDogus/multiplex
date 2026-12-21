import { js } from "@anomaly/tear/host/js";
import type { Effect } from "effect";
import type { Auth } from "../../../../apps/web/src/client/auth";
import type { WebClient } from "../../../../apps/web/src/client/index";
import type { Arbiter } from "../../../../apps/web/src/client/syncplay/arbiter";
import type { SyncPlaySession } from "../../../../apps/web/src/client/syncplay/session";

/** One viewer's actions, carried out with the real web client (`createWebClient`). */
export type PeerAction =
  /** Sign in with a PIN, join `room` (or create one), then open SyncPlay. */
  | { readonly kind: "join"; readonly room: string | null }
  | { readonly kind: "play" | "pause"; readonly positionMs: number }
  | { readonly kind: "seek"; readonly positionMs: number }
  | { readonly kind: "chat"; readonly body: string }
  | { readonly kind: "react"; readonly emoji: string }
  | { readonly kind: "reconnect" };

export type PeerReply =
  | { readonly ok: true; readonly room?: string }
  | { readonly ok: false; readonly error: string };

export type PeerSnapshot = {
  readonly joined: boolean;
  readonly open: boolean;
  readonly room: string | null;
  readonly commandId: number;
  readonly paused: boolean;
  /** Where the shared timeline says playback is now (`Arbiter.positionAt`). */
  readonly positionMs: number;
  readonly authority: "Confirmed" | "Claimed";
  readonly chat: readonly { readonly id: string; readonly body: string }[];
  readonly reactions: readonly string[];
  readonly seats: readonly string[];
};

type Ran<A> =
  | { readonly ok: true; readonly value: A }
  | { readonly ok: false; readonly error: string };

type Peer = {
  readonly client: WebClient;
  readonly auth: typeof Auth;
  readonly arbiter: typeof Arbiter;
  /** Runs a client call to completion; its typed failure becomes the reply's message. */
  readonly run: <A, E extends { readonly message: string }>(
    effect: Effect.Effect<A, E>,
  ) => Promise<Ran<A>>;
  readonly swallowSendErrors: boolean;
  sync: SyncPlaySession | null;
};

const chatMax = 20;

/**
 * A SyncPlay viewer running the real `@multiplex/web` client in its own process: PIN sign-in on
 * the emulator, Watch Together room create/join, and `connectSyncPlay` over a WebSocket, all
 * through tear's switch.
 *
 * Planted bug `swallow-send-error`: the page reports a chat as sent even when the session was
 * not connected (a success-shaped fallback), so the viewer believes a message the room never got.
 */
export function peerHost() {
  return js<Peer, PeerAction, PeerSnapshot>({
    async start(ctx) {
      const [client, config, auth, arbiter, { Effect, Result }] = await Promise.all([
        import("../../../../apps/web/src/client/index"),
        import("../../../../apps/web/src/client/config"),
        import("../../../../apps/web/src/client/auth"),
        import("../../../../apps/web/src/client/syncplay/arbiter"),
        import("effect"),
      ]);
      const origin = ctx.urls["emulator"];
      if (origin === undefined) throw new Error("peer host: the system has no emulator node");
      return {
        client: client.createWebClient({
          endpoints: config.Endpoints.emulator(origin),
          identity: config.ClientIdentity.make(`tear-${ctx.node}`),
        }),
        auth: auth.Auth,
        arbiter: arbiter.Arbiter,
        run: async (effect) => {
          const result = await Effect.runPromise(Effect.result(effect));
          return Result.isSuccess(result)
            ? { ok: true, value: result.success }
            : { ok: false, error: result.failure.message };
        },
        swallowSendErrors: ctx.bug === "swallow-send-error",
        sync: null,
      };
    },
    act: (peer, action, ctx) => perform(peer, action, ctx.node),
    observe(peer) {
      const sync = peer.sync;
      if (!sync)
        return {
          joined: false,
          open: false,
          room: null,
          commandId: 0,
          paused: true,
          positionMs: 0,
          authority: "Confirmed",
          chat: [],
          reactions: [],
          seats: [],
        };
      const state = sync.state();
      return {
        joined: true,
        open: sync.isOpen(),
        room: sync.room,
        commandId: state.commandId,
        paused: state.paused,
        positionMs: peer.arbiter.positionAt(state, Date.now()),
        authority: state.authority.kind,
        chat: sync.chat().map((m) => ({ id: m.id, body: m.body })),
        reactions: sync.reactions().map((r) => r.id),
        seats: [...sync.seats().keys()].toSorted(),
      };
    },
    stop: (peer) => peer.sync?.close(),
  });
}

async function perform(peer: Peer, action: PeerAction, node: string): Promise<PeerReply> {
  const { client } = peer;
  if (action.kind === "join") {
    peer.sync?.close();
    peer.sync = null;
    const { endpoints, identity } = client.ctx;
    if (endpoints.kind !== "Emulator")
      return { ok: false, error: "only the emulator approves PINs" };
    const pin = await peer.run(client.createPin());
    if (!pin.ok) return pin;
    const approved = await peer.run(peer.auth.approveOnEmulator(endpoints, identity, pin.value.id));
    if (!approved.ok) return approved;
    const token = approved.value.authToken;
    if (token === null)
      return { ok: false, error: `PIN ${pin.value.id} was approved without a token` };
    const session = await peer.run(client.signIn(token));
    if (!session.ok) return session;
    const room = await peer.run(
      action.room === null
        ? client.rooms.create(session.value, {
            title: `${node}'s room`,
            sourceUri: "server://multiplex-local-pms/library/metadata/101",
          })
        : client.rooms.join(session.value, action.room),
    );
    if (!room.ok) return room;
    const sync = await peer.run(client.syncplay(session.value, room.value, { chatMax }));
    if (!sync.ok) return sync;
    peer.sync = sync.value;
    return { ok: true, room: room.value.id };
  }
  const sync = peer.sync;
  if (!sync) return { ok: false, error: `${node} has not joined a room` };
  switch (action.kind) {
    case "play":
    case "pause":
      return done(await peer.run(sync.setPaused(action.kind === "pause", action.positionMs)));
    case "seek":
      return done(await peer.run(sync.seek(action.positionMs)));
    case "chat": {
      const sent = done(await peer.run(sync.sendChat(action.body)));
      return peer.swallowSendErrors ? { ok: true } : sent;
    }
    case "react":
      return done(await peer.run(sync.react(action.emoji)));
    case "reconnect":
      return done(await peer.run(sync.reconnect()));
  }
}

const done = <A>(r: Ran<A>): PeerReply => (r.ok ? { ok: true } : r);
