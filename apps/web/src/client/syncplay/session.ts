import { Effect, Result } from "effect";
import { SyncPlayError } from "../errors";
import { Arbiter, type ArbiterState, type ArbiterStep } from "./arbiter";
import { Frames, type Inbound } from "./frames";
import { ChatLog, type ChatMessage, type Reaction, ReactionSeen } from "./social";

export type Seat = { readonly username: string; readonly isReady: boolean | null };

export type SyncPlayEvent =
  | { readonly kind: "Welcome"; readonly username: string }
  | { readonly kind: "Seats"; readonly seats: ReadonlyMap<string, Seat> }
  | { readonly kind: "Playback"; readonly step: ArbiterStep; readonly setBy: string | null }
  | { readonly kind: "Chat"; readonly message: ChatMessage }
  | { readonly kind: "Reaction"; readonly reaction: Reaction }
  | { readonly kind: "ProtocolError"; readonly message: string }
  | { readonly kind: "Closed"; readonly code: number; readonly reason: string };

export type SyncPlayOptions = {
  /** SyncPlay WebSocket endpoint, for example `Endpoints.syncplay`. */
  readonly url: string;
  /** Emulator only: live SyncPlay must never see the Plex token. */
  readonly token?: string;
  readonly room: string;
  readonly username: string;
  readonly chatMax: number;
  readonly timeoutMs?: number;
  readonly now?: () => number;
  /** Measured player position, so heartbeats correct real drift rather than modelled drift. */
  readonly localPositionMs?: () => number | undefined;
  /** Silent-link detection; defaults to {@link Liveness.live}. `"off"` disables it. */
  readonly liveness?: Liveness | "off";
};

/**
 * How long an open link may stay silent. After `idlePingMs` with no inbound frame the peer sends
 * a `Ping`; if nothing at all arrives within `pongTimeoutMs` after that, the link is dead even
 * though no FIN or RST ever came (a NAT or proxy blackhole), and the session closes it.
 */
export type Liveness = { readonly idlePingMs: number; readonly pongTimeoutMs: number };

export const Liveness = {
  live: { idlePingMs: 15_000, pongTimeoutMs: 5_000 },
} as const satisfies Record<string, Liveness>;

/** Close code and reason for a link the watchdog declared dead. */
const heartbeatTimeout = { code: 4000, reason: "Heartbeat timeout" } as const;

/**
 * Timers for one socket's liveness: `alive` on every inbound frame restarts the idle window;
 * when it lapses `probe` runs and a deadline starts, and if that lapses too `expire` runs.
 */
function watchdog(
  config: Liveness | "off",
  handlers: { readonly probe: () => void; readonly expire: () => void },
) {
  let timer: ReturnType<typeof setTimeout> | undefined;
  const stop = () => {
    if (timer !== undefined) clearTimeout(timer);
    timer = undefined;
  };
  const arm = (ms: number, then: () => void) => {
    stop();
    timer = setTimeout(then, ms);
  };
  return {
    alive() {
      if (config === "off") return;
      const { idlePingMs, pongTimeoutMs } = config;
      arm(idlePingMs, () => {
        handlers.probe();
        arm(pongTimeoutMs, () => {
          timer = undefined;
          handlers.expire();
        });
      });
    },
    stop,
  };
}
type Watchdog = ReturnType<typeof watchdog>;

type Link =
  | { readonly kind: "Idle" }
  | { readonly kind: "Open"; readonly socket: WebSocket; readonly watchdog: Watchdog }
  | { readonly kind: "Closed" };

const recentReactions = 32;

/**
 * Direct SyncPlay 1.6.4 peer. Holds the arbitrated playback state, seats, the chat log and
 * recent reactions; every inbound frame is decoded at the boundary and then reduced.
 */
export function connectSyncPlay(options: SyncPlayOptions) {
  const now = options.now ?? Date.now;
  const timeoutMs = options.timeoutMs ?? 8000;
  const liveness = options.liveness ?? Liveness.live;
  let link: Link = { kind: "Idle" };
  let state: ArbiterState = Arbiter.initial(options.username, now());
  let confirmed: ArbiterState = state;
  /**
   * Whether the room has an authoritative timeline: a numbered command, or a live counter-only
   * State (which never carries `commandId`) that is already playing or past the start.
   */
  let authoritative = false;
  let seats = new Map<string, Seat>();
  let chat = ChatLog.empty(options.chatMax);
  let seen = ReactionSeen.empty(recentReactions * 4);
  let reactions: readonly Reaction[] = [];
  let reactionCounter = 0;
  let chatCounter = 0;
  const listeners = new Set<(event: SyncPlayEvent) => void>();

  function emit(event: SyncPlayEvent) {
    for (const listener of listeners) listener(event);
  }

  function setSeat(username: string, isReady: boolean | null) {
    seats = new Map(seats).set(username, { username, isReady });
    emit({ kind: "Seats", seats });
  }

  /** Arbiter event for a State frame, or `undefined` when a counter-only frame carries nothing new. */
  function remoteEvent(
    current: ArbiterState,
    frame: Extract<Inbound, { State: unknown }>["State"],
  ) {
    const { playstate, ignoringOnTheFly } = frame;
    const setBy = playstate.setBy ?? null;
    const base = {
      kind: "remote_state" as const,
      nowMs: now(),
      paused: playstate.paused,
      positionMs: playstate.position * 1000,
    };
    if (frame.commandId !== undefined)
      return { ...base, fromDeviceId: setBy, commandId: frame.commandId };
    // Live counter-only frames: a server counter means another peer changed playback; a client
    // counter acknowledges our own command; anything else is a heartbeat for the current state.
    if ((ignoringOnTheFly?.server ?? 0) > 0)
      return { ...base, fromDeviceId: setBy, commandId: current.commandId + 1 };
    const clientAck = ignoringOnTheFly?.client ?? 0;
    if (clientAck > 0)
      return clientAck === current.commandId
        ? { ...base, fromDeviceId: options.username, commandId: current.commandId }
        : undefined;
    if (current.authority.kind === "Claimed") return undefined;
    return { ...base, fromDeviceId: setBy, commandId: current.commandId };
  }

  /** Drop to `Closed`; claims the dropped socket never had acknowledged are rolled back. */
  function unlink() {
    if (link.kind === "Open") link.watchdog.stop();
    link = { kind: "Closed" };
    // Unacknowledged claims belong to the dropped socket; roll back so the room's
    // replayed state on reconnect is never rejected as stale.
    if (state.authority.kind === "Claimed") state = confirmed;
  }

  function receive(frame: Inbound, reply: (frame: string) => void) {
    if ("Hello" in frame) return emit({ kind: "Welcome", username: frame.Hello.username });
    if ("Ping" in frame) return reply(Frames.pong(frame.Ping));
    if ("State" in frame) {
      const event = remoteEvent(state, frame.State);
      const serverAck = frame.State.ignoringOnTheFly?.server ?? 0;
      // Answer every counter-only tick (and server changes) so the live server keeps us in sync.
      if (frame.State.commandId === undefined || serverAck > 0) {
        const { paused, position } = frame.State.playstate;
        reply(Frames.serverAck(serverAck, paused, position * 1000, frame.State.ping));
      }
      if (!event) return;
      const { commandId, playstate } = frame.State;
      if (commandId === undefined ? !playstate.paused || playstate.position > 0 : commandId > 0)
        authoritative = true;
      const localPositionMs = options.localPositionMs?.();
      const step = Arbiter.step(state, {
        ...event,
        ...(localPositionMs === undefined ? {} : { localPositionMs }),
      });
      state = step.state;
      if (state.authority.kind === "Confirmed") confirmed = state;
      return emit({ kind: "Playback", step, setBy: frame.State.playstate.setBy ?? null });
    }
    if ("Set" in frame) {
      for (const [username, entry] of Object.entries(frame.Set.user ?? {})) {
        if (entry.event?.left) {
          seats = new Map(seats);
          seats.delete(username);
          emit({ kind: "Seats", seats });
        } else if (entry.event?.joined && !seats.has(username)) setSeat(username, null);
      }
      if (frame.Set.ready) setSeat(frame.Set.ready.username, frame.Set.ready.isReady);
      return;
    }
    if ("List" in frame) {
      const members = frame.List[options.room] ?? {};
      seats = new Map(
        Object.entries(members).map(([username, m]) => [
          username,
          { username, isReady: m.isReady ?? null },
        ]),
      );
      return emit({ kind: "Seats", seats });
    }
    if ("Chat" in frame) {
      const c = frame.Chat;
      const message: ChatMessage = {
        id: c.id,
        userId: c.userId ?? null,
        author: c.username ?? c.author ?? "Unknown viewer",
        body: c.body,
        sentAtMs: c.sentAtMs ?? now(),
      };
      const next = ChatLog.append(chat, message);
      if (next === chat) return;
      chat = next;
      return emit({ kind: "Chat", message });
    }
    if ("Reaction" in frame) {
      const r = frame.Reaction;
      if (ReactionSeen.has(seen, r.id)) return;
      seen = ReactionSeen.add(seen, r.id);
      const reaction: Reaction = {
        id: r.id,
        userId: r.userId ?? null,
        author: r.username ?? r.author ?? "Unknown viewer",
        emoji: r.emoji,
        sentAtMs: r.sentAtMs ?? now(),
      };
      reactions = [...reactions, reaction].slice(-recentReactions);
      return emit({ kind: "Reaction", reaction });
    }
    if ("Error" in frame)
      return emit({
        kind: "ProtocolError",
        message: `Server rejected a frame: ${JSON.stringify(frame.Error)}`,
      });
  }

  const open = Effect.callback<void, SyncPlayError>((resume) => {
    const url = new URL(options.url);
    if (options.token !== undefined) url.searchParams.set("X-Plex-Token", options.token);
    const socket = new WebSocket(url.href);
    let welcomed = false;
    let settled = false;
    /** Set when the watchdog gave up on this socket: its late close event is not news. */
    let abandoned = false;
    const dog = watchdog(liveness, {
      probe: () => {
        if (socket.readyState === WebSocket.OPEN) socket.send(Frames.ping(now()));
      },
      expire: () => {
        if (link.kind !== "Open" || link.socket !== socket) return;
        abandoned = true;
        // No close handshake will come back through a blackhole; stop waiting for one.
        socket.close(heartbeatTimeout.code, heartbeatTimeout.reason);
        unlink();
        emit({ kind: "Closed", ...heartbeatTimeout });
      },
    });
    const settle = (effect: Effect.Effect<void, SyncPlayError>) => {
      if (settled) return;
      settled = true;
      resume(effect);
    };
    socket.addEventListener("open", () => {
      socket.send(Frames.hello(options.username, options.room));
      socket.send(Frames.list());
    });
    socket.addEventListener("message", (message) => {
      // The room has moved on from a socket the watchdog gave up on; a late frame is stale.
      if (abandoned) return;
      // Any inbound frame, even an undecodable one, proves the link is alive.
      if (link.kind === "Open" && link.socket === socket) dog.alive();
      if (typeof message.data !== "string") return;
      const decoded = Frames.decode(message.data);
      if (Result.isFailure(decoded)) {
        emit({ kind: "ProtocolError", message: `Undecodable SyncPlay frame: ${decoded.failure}` });
        return;
      }
      receive(decoded.success, (frame) => {
        if (socket.readyState === WebSocket.OPEN) socket.send(frame);
      });
      if ("Hello" in decoded.success) welcomed = true;
      // The server answers Hello with the room's current State; then we are in sync.
      if (welcomed && "State" in decoded.success && !settled) {
        link = { kind: "Open", socket, watchdog: dog };
        dog.alive();
        settle(Effect.void);
      }
    });
    socket.addEventListener("close", (event) => {
      dog.stop();
      if (link.kind === "Open" && link.socket === socket) unlink();
      settle(
        Effect.fail(
          new SyncPlayError({
            reason: "ConnectFailed",
            message: `SyncPlay closed before joining room ${options.room} (code ${event.code}${event.reason ? `: ${event.reason}` : ""}). Join the room over Watch Together first, then retry.`,
          }),
        ),
      );
      if (!abandoned) emit({ kind: "Closed", code: event.code, reason: event.reason });
    });
    return Effect.sync(() => {
      if (!settled) socket.close(1000, "Connect interrupted");
    });
  }).pipe(
    Effect.timeoutOrElse({
      duration: timeoutMs,
      orElse: () =>
        Effect.fail(
          new SyncPlayError({
            reason: "Timeout",
            message: `SyncPlay did not answer Hello for room ${options.room} within ${timeoutMs}ms. Check the SyncPlay endpoint is reachable, then retry.`,
          }),
        ),
    }),
  );

  function send(frame: string): Effect.Effect<void, SyncPlayError> {
    if (link.kind !== "Open" || link.socket.readyState !== WebSocket.OPEN)
      return Effect.fail(
        new SyncPlayError({
          reason: "NotConnected",
          message: `Not connected to room ${options.room}; the action was not sent. Reconnect, then retry.`,
        }),
      );
    link.socket.send(frame);
    return Effect.void;
  }

  function command(step: ArbiterStep): Effect.Effect<void, SyncPlayError> {
    const action = step.action;
    if (action.kind === "broadcast") {
      return send(Frames.state(action.commandId, action.paused, action.positionMs, true)).pipe(
        Effect.tap(() =>
          Effect.sync(() => {
            state = step.state;
            emit({ kind: "Playback", step, setBy: options.username });
          }),
        ),
      );
    }
    state = step.state;
    emit({ kind: "Playback", step, setBy: options.username });
    return Effect.void;
  }

  function disconnect(reason: string) {
    if (link.kind === "Open") link.socket.close(1000, reason);
    unlink();
  }

  const session = {
    username: options.username,
    room: options.room,
    state: () => state,
    hasAuthoritativeState: () => authoritative || state.commandId > 0,
    seats: (): ReadonlyMap<string, Seat> => seats,
    chat: () => chat.messages,
    reactions: () => reactions,
    isOpen: () => link.kind === "Open",
    subscribe(listener: (event: SyncPlayEvent) => void) {
      listeners.add(listener);
      return () => {
        listeners.delete(listener);
      };
    },
    seek: (positionMs: number) =>
      command(Arbiter.step(state, { kind: "local_seek", nowMs: now(), positionMs })),
    setPaused: (paused: boolean, positionMs: number) =>
      command(Arbiter.step(state, { kind: "local_playstate", nowMs: now(), paused, positionMs })),
    setReady: (isReady: boolean) => send(Frames.ready(isReady)),
    refreshSeats: () => send(Frames.list()),
    sendChat: (body: string) =>
      send(Frames.chat(`${options.username}-${now()}-${++chatCounter}`, body)),
    react: (emoji: string) =>
      send(Frames.reaction(`${options.username}-${now()}-${++reactionCounter}`, emoji)),
    /** Resolve once `predicate` holds, checking now and after every event. */
    waitUntil: (label: string, predicate: () => boolean, waitMs = timeoutMs) =>
      Effect.callback<void, SyncPlayError>((resume) => {
        if (predicate()) return resume(Effect.void);
        const stop = session.subscribe(() => {
          if (!predicate()) return;
          stop();
          resume(Effect.void);
        });
        return Effect.sync(stop);
      }).pipe(
        Effect.timeoutOrElse({
          duration: waitMs,
          orElse: () =>
            Effect.fail(
              new SyncPlayError({
                reason: "Timeout",
                message: `Timed out after ${waitMs}ms waiting for ${label} in room ${options.room}.`,
              }),
            ),
        }),
      ),
    /** Drop the socket and rejoin. Playback state is kept; the server replays state and chat. */
    reconnect: () =>
      Effect.suspend(() => {
        disconnect("Reconnecting");
        return open;
      }),
    close: () => disconnect("Left room"),
  };

  return open.pipe(Effect.as(session));
}

export type SyncPlaySession = Effect.Success<ReturnType<typeof connectSyncPlay>>;
