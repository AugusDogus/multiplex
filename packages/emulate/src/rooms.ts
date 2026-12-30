import type { ServerWebSocket } from "bun";
import { Result, Schema as S } from "effect";

const text = S.NonEmptyString;
const count = S.Int.check(S.isGreaterThanOrEqualTo(0));
const RoomFields = S.Struct({
  sourceUri: S.optionalKey(text),
  title: S.optionalKey(text),
  type: S.optionalKey(text),
  users: S.optionalKey(S.NullOr(S.Array(count))),
});
const roomInput = S.decodeUnknownResult(S.fromJsonString(RoomFields));
const inviteInput = S.decodeUnknownResult(
  S.fromJsonString(S.Struct({ users: S.Array(count).check(S.isMinLength(1)) })),
);
const decode = S.decodeUnknownResult(
  S.fromJsonString(
    S.Union([
      S.Struct({
        Hello: S.Struct({
          version: S.Literal("1.6.4"),
          room: S.Struct({ name: text }),
          username: text,
        }),
      }),
      S.Struct({ List: S.Struct({}) }),
      S.Struct({
        Set: S.Struct({
          ready: S.optionalKey(S.Struct({ isReady: S.NullOr(S.Boolean) })),
          file: S.optionalKey(S.Struct({ name: S.String })),
        }),
      }),
      S.Struct({ Ping: S.Json }),
      S.Struct({ Pong: S.Json }),
      S.Struct({
        State: S.Struct({
          commandId: S.optionalKey(count),
          playstate: S.Struct({
            paused: S.Boolean,
            position: S.Finite.check(S.isGreaterThanOrEqualTo(0)),
            doSeek: S.optionalKey(S.Boolean),
          }),
          ignoringOnTheFly: S.optionalKey(
            S.Struct({ client: S.optionalKey(count), server: S.optionalKey(count) }),
          ),
          ping: S.optionalKey(
            S.Struct({
              latencyCalculation: S.optionalKey(S.Finite),
              clientLatencyCalculation: S.optionalKey(S.Finite),
            }),
          ),
        }),
      }),
    ]),
  ),
);
type Socket = ServerWebSocket<{ userId: number }>;
type Member = {
  username: string;
  userId: number;
  isReady: boolean | null;
  /** The client's own stamp and when it came. Handed back once, as SyncPlay's server does. */
  stamp: { readonly sent: number; readonly arrivedMs: number } | undefined;
  /**
   * Changes announced to this client that it has not acknowledged (`serverIgnoringOnTheFly` in
   * SyncPlay's `protocols.py`). Until it has, it hears of further changes but gets no ticks, and
   * every State it sends is ignored.
   */
  announced: number;
  /** The client's last counter, handed back once with the next State (`clientIgnoringOnTheFly`). */
  receipt: number;
  /** Seconds from a State leaving here to the client's answer; 0 until one has come. */
  rtt: number;
};
function createRoom(id: string, host: number, url: URL, input: typeof RoomFields.Type) {
  const users = new Set([host, ...(input.users ?? [])]);
  const peers = new Map<Socket, Member>();
  /** Plex gives whole seconds, and a room three hours. */
  const startsAt = Math.floor(Date.now() / 1000);
  let commandId = 0;
  let changed = performance.now();
  let playback: { position: number; paused: boolean; setBy: string | null } = {
    position: 0,
    paused: true,
    setBy: null,
  };
  function snapshot() {
    return {
      id,
      title: input.title ?? "Movie Night",
      type: input.type ?? "movie",
      sourceUri: input.sourceUri ?? "server://multiplex-local-pms/library/metadata/101",
      syncplayHost: url.hostname,
      createdBy: host,
      startsAt,
      updatedAt: startsAt,
      endsAt: startsAt + 10_800,
      syncplayPort: Number(url.port) || (url.protocol === "https:" ? 443 : 80),
      users: Array.from(users, (userId) => ({ id: userId, title: `Viewer ${userId}` })),
    };
  }
  function broadcast(frame: unknown) {
    const json = JSON.stringify(frame);
    for (const peer of peers.keys()) peer.send(json);
  }
  function position() {
    return playback.position + (playback.paused ? 0 : (performance.now() - changed) / 1000);
  }
  /** `change`: somebody changed the room, so this must be acknowledged. Whoever did it hears it too. */
  function state(peer: Socket, change?: { readonly doSeek: boolean }) {
    const member = peers.get(peer);
    if (!member) return;
    if (change) member.announced += 1;
    else if (member.announced > 0) return;
    const { stamp, receipt, announced } = member;
    member.stamp = undefined;
    member.receipt = 0;
    peer.send(
      JSON.stringify({
        State: {
          commandId,
          playstate: { ...playback, position: position(), doSeek: change?.doSeek ?? false },
          ignoringOnTheFly: { client: receipt, server: announced },
          ping: {
            serverRtt: member.rtt,
            latencyCalculation: Date.now() / 1000,
            // The time the stamp waited here is not network delay.
            clientLatencyCalculation: stamp
              ? stamp.sent + (performance.now() - stamp.arrivedMs) / 1000
              : 0,
          },
        },
      }),
    );
  }
  function presence(username: string, event: "joined" | "left") {
    broadcast({ Set: { user: { [username]: { room: { name: id }, event: { [event]: true } } } } });
  }
  function remove(peer: Socket) {
    const member = peers.get(peer);
    peers.delete(peer);
    if (member) presence(member.username, "left");
  }
  function disconnect(user?: number) {
    for (const [peer, member] of peers) {
      if (user === undefined || member.userId === user) {
        remove(peer);
        peer.close(1000, "Left room");
      }
    }
  }
  function join(peer: Socket, username: string) {
    const { userId } = peer.data;
    if (!users.has(userId)) return peer.close(1008, "Join the room first");
    peers.set(peer, {
      username,
      userId,
      isReady: null,
      stamp: undefined,
      announced: 0,
      receipt: 0,
      rtt: 0,
    });
    peer.send(JSON.stringify({ Hello: { version: "1.6.4", room: { name: id }, username } }));
    presence(username, "joined");
    state(peer);
  }
  function receive(peer: Socket, frame: Exclude<ReturnType<typeof decodeFrame>, undefined>) {
    const member = peers.get(peer);
    if (!member) return;
    if ("Ping" in frame) peer.send(JSON.stringify({ Pong: frame.Ping }));
    if ("List" in frame) {
      const list = Array.from(peers.values(), (m) => [
        m.username,
        { isReady: m.isReady, position: position() },
      ]);
      peer.send(JSON.stringify({ List: { [id]: Object.fromEntries(list) } }));
    }
    if ("Set" in frame && frame.Set.ready) {
      member.isReady = frame.Set.ready.isReady;
      broadcast({ Set: { ready: { username: member.username, isReady: member.isReady } } });
    }
    if ("State" in frame) {
      const { playstate, ignoringOnTheFly: counters, commandId: claim, ping } = frame.State;
      if (ping?.latencyCalculation)
        member.rtt = Math.max(0, Date.now() / 1000 - ping.latencyCalculation);
      if (ping?.clientLatencyCalculation)
        member.stamp = { sent: ping.clientLatencyCalculation, arrivedMs: performance.now() };
      if (counters?.server === member.announced) member.announced = 0;
      if (counters?.client !== undefined) member.receipt = counters.client;
      if (member.announced > 0) return;
      // Legacy observers echo server ticks with client=0. Relays must not become new claims.
      const ack = counters?.client ?? 0;
      if (claim === undefined && counters && ack === 0) return;
      if (claim !== undefined && claim <= commandId) {
        state(peer);
        return;
      }
      commandId = claim ?? commandId + 1;
      changed = performance.now();
      playback = { position: playstate.position, paused: playstate.paused, setBy: member.username };
      for (const other of peers.keys()) state(other, { doSeek: playstate.doSeek ?? false });
    }
  }
  return {
    host,
    users,
    peers,
    snapshot,
    join,
    receive,
    disconnect,
    remove,
    tick() {
      for (const peer of peers.keys()) state(peer);
    },
  };
}

function decodeFrame(message: string) {
  const result = decode(message);
  return Result.isSuccess(result) ? result.success : undefined;
}
export function rooms() {
  const all = new Map<string, ReturnType<typeof createRoom>>();
  const active = new Map<Socket, ReturnType<typeof createRoom>>();
  /**
   * SyncPlay's server gives each connection a name of its own, across all rooms and whatever the
   * case: one that is taken gets underscores (`findFreeUsername` in its `server.py`).
   */
  function freeName(wanted: string) {
    const taken = new Set(
      Array.from(all.values()).flatMap((room) =>
        Array.from(room.peers.values(), (member) => member.username.toLowerCase()),
      ),
    );
    let name = wanted;
    if (taken.has(name.toLowerCase()) && name.endsWith("_")) name = name.replace(/_+$/, "") || "_";
    while (taken.has(name.toLowerCase())) name += "_";
    return name;
  }
  let next = 1;
  async function route(req: Request, url: URL, userId: number) {
    const { pathname: path } = url;
    // Control clients use fresh synthetic accounts. Expose only room summaries
    // here, keeping /rooms and SyncPlay scoped to membership.
    if (path === "/emulate/rooms" && req.method === "GET")
      return Response.json({
        rooms: Array.from(all.values(), (room) => {
          const { id, title, type } = room.snapshot();
          return { id, title, type };
        }),
      });
    if (path === "/rooms") {
      if (req.method === "GET")
        return Response.json({
          rooms: Array.from(all.values())
            .filter((r) => r.users.has(userId))
            .map((r) => r.snapshot()),
        });
      if (req.method !== "POST") return;
      const input = roomInput((await req.text()) || "{}");
      if (Result.isFailure(input))
        return Response.json({ error: "Invalid room settings" }, { status: 400 });
      const id = `room-${next++}`;
      const room = createRoom(id, userId, url, input.success);
      all.set(id, room);
      return Response.json(room.snapshot(), { status: 201 });
    }
    const match = /^\/rooms\/([^/]+)(?:\/(join|leave|invite))?$/.exec(path);
    const id = match?.[1];
    const room = id ? all.get(id) : undefined;
    if (!room || !id) return;
    const action = match?.[2];
    const isMember = room.users.has(userId);
    // As `together.plex.tv`: leaving takes only whoever asks off the room, whoever made it, and the
    // room ends with the last one in it.
    const leave = () => {
      room.users.delete(userId);
      room.disconnect(userId);
      if (room.users.size === 0) all.delete(id);
    };
    if (req.method === "POST" && action === "invite") {
      // `together.plex.tv`: the host adds Plex friends to a room that already exists.
      if (room.host !== userId)
        return Response.json({ error: "Only the host can invite to a room" }, { status: 403 });
      const input = inviteInput((await req.text()) || "{}");
      if (Result.isFailure(input))
        return Response.json({ error: "Invite needs { users: [Plex user IDs] }" }, { status: 400 });
      for (const user of input.success.users) room.users.add(user);
    } else if (req.method === "POST" && action === "join") room.users.add(userId);
    else if (req.method === "POST" && action === "leave") {
      leave();
    } else if (req.method === "DELETE" && !action) {
      if (!isMember) return Response.json({ error: "Room not found" }, { status: 404 });
      leave();
      return new Response(null, { status: 204 });
    } else if (req.method !== "GET" || action) return;
    else if (!isMember) return Response.json({ error: "Not in this room" }, { status: 403 });
    return Response.json(room.snapshot());
  }
  function message(peer: Socket, raw: string) {
    const frame = decodeFrame(raw);
    if (!frame) return peer.send(JSON.stringify({ Error: "Invalid SyncPlay 1.6.4 frame" }));
    const current = active.get(peer);
    if ("Hello" in frame) {
      const room = all.get(frame.Hello.room.name);
      if (!room || current) return peer.close(1008, "Invalid room or duplicate Hello");
      room.join(peer, freeName(frame.Hello.username));
      if (room.peers.has(peer)) active.set(peer, room);
    } else if (current) current.receive(peer, frame);
    else peer.close(1008, "Send Hello first");
  }
  return {
    all,
    route,
    message,
    close(peer: Socket) {
      active.get(peer)?.remove(peer);
      active.delete(peer);
    },
    reset() {
      for (const room of all.values()) room.disconnect();
      all.clear();
      active.clear();
      next = 1;
    },
  };
}
