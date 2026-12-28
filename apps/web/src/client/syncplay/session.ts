import { Latency } from "./latency";
import { Effect, Result } from "effect";
import { SyncPlayError } from "../errors";
import { Arbiter, type ArbiterState, type ArbiterStep } from "./arbiter";
import { Frames, type Inbound, SyncPlayWire } from "./frames";

export type Seat = { readonly username: string; readonly isReady: boolean | null };

export type SyncPlayEvent =
  | { readonly kind: "Welcome"; readonly username: string }
  | { readonly kind: "Seats"; readonly seats: ReadonlyMap<string, Seat> }
  | {
      readonly kind: "Playback";
      readonly step: ArbiterStep;
      readonly setBy: string | null;
      /** Where the player was when a frame came in; unset while it loads and for our own changes. */
      readonly playerMs?: number;
    }
  | { readonly kind: "ProtocolError"; readonly message: string }
  | { readonly kind: "Closed"; readonly code: number; readonly reason: string };

export type SyncPlayOptions = {
  /** SyncPlay WebSocket endpoint, for example `Endpoints.syncplay`. */
  readonly url: string;
  /** Emulator only: live SyncPlay must never see the Plex token. */
  readonly token?: string;
  readonly room: string;
  /** The name to ask for. The server answers `Hello` with the one it gave, see `username()`. */
  readonly username: string;
  /** Defaults to {@link SyncPlayWire.fromUrl}: live Plex hosts never see Multiplex extensions. */
  readonly wire?: SyncPlayWire;
  /** The room's `server://` item, announced with `Set.file` right after `Hello`. */
  readonly sourceUri?: string;
  readonly timeoutMs?: number;
  readonly now?: () => number;
  /**
   * Measured player position, so heartbeats correct real drift rather than modelled drift.
   * `undefined` while the player loads.
   */
  readonly localPositionMs?: () => number | undefined;
  /** Silent-link detection; defaults to {@link Liveness.live}. `"off"` disables it. */
  readonly liveness?: Liveness | "off";
};

/**
 * How long an open link may stay silent. After `idlePingMs` with no inbound frame the peer sends
 * a probe (`List` on live Plex, `Ping` on the emulator); if nothing at all arrives within `pongTimeoutMs` after that, the link is dead even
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

/**
 * Direct SyncPlay 1.6.4 peer. Holds the arbitrated playback state and seats; every inbound frame
 * is decoded at the boundary and then reduced.
 */
export function connectSyncPlay(options: SyncPlayOptions) {
  const now = options.now ?? Date.now;
  const timeoutMs = options.timeoutMs ?? 8000;
  const liveness = options.liveness ?? Liveness.live;
  const wire = options.wire ?? SyncPlayWire.fromUrl(options.url);
  let link: Link = { kind: "Idle" };
  let state: ArbiterState = Arbiter.initial(options.username, now());
  let confirmed: ArbiterState = state;
  /**
   * This connection's name in the room, from the server's Hello. It is not the one asked for when
   * another device of the same person, or our own lost connection, still has that.
   */
  let ownName = options.username;
  /**
   * Whether the room has an authoritative timeline: a numbered command, or a live counter-only
   * State (which never carries `commandId`) that is already playing or past the start.
   */
  let authoritative = false;
  let latency: Latency = Latency.none;
  let seats = new Map<string, Seat>();
  const listeners = new Set<(event: SyncPlayEvent) => void>();

  function emit(event: SyncPlayEvent) {
    for (const listener of listeners) listener(event);
  }

  function setSeat(username: string, isReady: boolean | null) {
    seats = new Map(seats).set(username, { username, isReady });
    emit({ kind: "Seats", seats });
  }

  /** Whether a frame is the receipt for a change of ours, which the server sends to everybody. */
  const isOurs = ({ ignoringOnTheFly, playstate }: Extract<Inbound, { State: unknown }>["State"]) =>
    (ignoringOnTheFly?.client ?? 0) > 0 && playstate.setBy === ownName;

  /** Arbiter event for a State frame, or `undefined` when a counter-only frame carries nothing new. */
  function remoteEvent(
    current: ArbiterState,
    frame: Extract<Inbound, { State: unknown }>["State"],
    positionMs: number,
  ) {
    const { playstate, ignoringOnTheFly } = frame;
    const setBy = playstate.setBy ?? null;
    const base = {
      kind: "remote_state" as const,
      nowMs: now(),
      paused: playstate.paused,
      positionMs,
    };
    if (frame.commandId !== undefined)
      return { ...base, fromDeviceId: setBy, commandId: frame.commandId };
    // Live counter-only frames: a client counter acknowledges our own command, also when the server
    // sends that change to everybody with its own counter; any other server counter means a peer
    // changed playback; anything else is a heartbeat for the current state.
    const clientAck = ignoringOnTheFly?.client ?? 0;
    if ((ignoringOnTheFly?.server ?? 0) > 0 && !isOurs(frame))
      return { ...base, fromDeviceId: setBy, commandId: current.commandId + 1 };
    if (clientAck > 0)
      return clientAck === current.commandId
        ? { ...base, fromDeviceId: ownName, commandId: current.commandId }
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
    if ("Hello" in frame) {
      ownName = frame.Hello.username;
      state = { ...state, localDeviceId: ownName };
      confirmed = { ...confirmed, localDeviceId: ownName };
      // As Plex clients do: ask for the seats, then name the room's item.
      reply(Frames.list());
      if (options.sourceUri !== undefined) reply(Frames.file(options.sourceUri));
      return emit({ kind: "Welcome", username: ownName });
    }
    // Live SyncPlay has no Ping/Pong; answering one there would be an unknown command.
    if ("Ping" in frame) return wire === "Emulator" ? reply(Frames.pong(frame.Ping)) : undefined;
    if ("State" in frame) {
      const { paused, position } = frame.State.playstate;
      const ping = frame.State.ping ?? {};
      latency = Latency.measure(latency, ping, now());
      // The room played on while this frame was on its way.
      const roomMs = position * 1000 + (paused ? 0 : latency.forwardMs);
      const { client: clientAck = 0, server: serverAck = 0 } = frame.State.ignoringOnTheFly ?? {};
      const claimed = state.authority.kind === "Claimed";
      const localPositionMs = options.localPositionMs?.();
      if (claimed && serverAck > 0 && clientAck < state.commandId && isOurs(frame.State)) {
        // The server ignores us until it is acknowledged, so it has dropped every claim since the
        // one that comes back here. The acknowledgement carries the newest.
        state = Arbiter.sentAgain(state, now());
        const answer = { server: serverAck, ping: Latency.answer(latency, ping) };
        reply(Frames.state(wire, state.commandId, state.paused, state.positionMs, true, answer));
      }
      // Answer every counter-only tick (and server changes) so the live server keeps us in sync.
      else if (frame.State.commandId === undefined || serverAck > 0) {
        // A peer's change moves this player too, so its old position means nothing yet.
        const measured = serverAck > 0 ? undefined : localPositionMs;
        const reported = Arbiter.reportedPositionMs(roomMs, paused, measured);
        reply(Frames.serverAck(serverAck, paused, reported, Latency.answer(latency, ping)));
      }
      // A claim whose receipt never comes must not keep us apart: from here on this tick counts.
      const numbered = frame.State.commandId ?? state.commandId;
      const isReceipt = serverAck > 0 || clientAck === state.commandId;
      if (!isReceipt && numbered <= state.commandId && Arbiter.isUnanswered(state, now()))
        state = { ...state, commandId: numbered, authority: { kind: "Confirmed" } };
      const event = remoteEvent(state, frame.State, roomMs);
      if (!event) return;
      const { commandId, playstate } = frame.State;
      if (commandId === undefined ? !playstate.paused || playstate.position > 0 : commandId > 0)
        authoritative = true;
      const measured = localPositionMs === undefined ? {} : { localPositionMs };
      const step = Arbiter.step(state, { ...event, ...measured });
      state = step.state;
      if (state.authority.kind === "Confirmed") confirmed = state;
      return emit({
        kind: "Playback",
        step,
        setBy: frame.State.playstate.setBy ?? null,
        ...(localPositionMs === undefined ? {} : { playerMs: localPositionMs }),
      });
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
    latency = Latency.none;
    /** Set when the watchdog gave up on this socket: its late close event is not news. */
    let abandoned = false;
    const dog = watchdog(liveness, {
      probe: () => {
        if (socket.readyState === WebSocket.OPEN) socket.send(Frames.probe(wire, now()));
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
            message:
              "The Watch Together room could not be joined. It may have ended. Try again, or ask the host for a new link.",
            detail: `SyncPlay closed before joining room ${options.room} (code ${event.code}${event.reason ? `: ${event.reason}` : ""})`,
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
            message: "Watch Together did not answer. Check your connection, then try again.",
            detail: `SyncPlay did not answer Hello for room ${options.room} within ${timeoutMs} ms`,
          }),
        ),
    }),
  );

  function send(frame: string): Effect.Effect<void, SyncPlayError> {
    if (link.kind !== "Open" || link.socket.readyState !== WebSocket.OPEN)
      return Effect.fail(
        new SyncPlayError({
          reason: "NotConnected",
          message:
            "You are not connected to the room, so the others did not get that. Reconnect, then try again.",
          detail: `Not connected to room ${options.room}`,
        }),
      );
    link.socket.send(frame);
    return Effect.void;
  }

  function command(step: ArbiterStep): Effect.Effect<void, SyncPlayError> {
    const action = step.action;
    if (action.kind === "broadcast") {
      return send(
        Frames.state(wire, action.commandId, action.paused, action.positionMs, true),
      ).pipe(
        Effect.tap(() =>
          Effect.sync(() => {
            state = step.state;
            emit({ kind: "Playback", step, setBy: ownName });
          }),
        ),
      );
    }
    state = step.state;
    emit({ kind: "Playback", step, setBy: ownName });
    return Effect.void;
  }

  function disconnect(reason: string) {
    if (link.kind === "Open") link.socket.close(1000, reason);
    unlink();
  }

  const session = {
    username: () => ownName,
    room: options.room,
    state: () => state,
    hasAuthoritativeState: () => authoritative || state.commandId > 0,
    seats: (): ReadonlyMap<string, Seat> => seats,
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
                message: "The room took too long to answer. Try again.",
                detail: `Timed out after ${waitMs} ms waiting for ${label} in room ${options.room}`,
              }),
            ),
        }),
      ),
    /** Drop the socket and rejoin. Playback state is kept; the server replays state and seats. */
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
