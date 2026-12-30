import { Effect, Result, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { Session } from "./auth";
import { HttpStatusError, type RequestError, SyncPlayError } from "./errors";
import { requestJson, requestVoid } from "./http";
import { Lenient } from "./lenient";

/** Whoever has no name that can be shown is in the room all the same. */
const nameless = "Someone";
const RoomUser = S.Struct({
  id: S.Int,
  title: S.String.pipe(
    S.catchDecoding(() => Effect.succeedSome(nameless)),
    S.withDecodingDefaultKey(Effect.succeed(nameless)),
  ),
});

export const Room = S.Struct({
  id: S.String,
  title: S.String,
  type: S.optionalKey(S.String),
  sourceUri: S.optionalKey(S.String),
  syncplayHost: S.optionalKey(S.String),
  syncplayPort: S.optionalKey(S.Int),
  users: S.Array(RoomUser),
  /** The account that made the room; live Plex only. */
  createdBy: S.optionalKey(S.Int),
  /** When it was made, in whole seconds. */
  startsAt: S.optionalKey(S.Finite),
});
export type Room = typeof Room.Type;
const OneRoom = Lenient.schema(Room);
const decodeRoom = Lenient.decoder(Room);

export type RoomInput = {
  readonly title: string;
  readonly sourceUri: string;
  readonly users?: readonly number[];
};

const url = (ctx: PlexContext, path: string) => new URL(path, ctx.endpoints.together);
const opts = (ctx: PlexContext, session: Session) => ({
  identity: ctx.identity,
  token: session.token,
});
const roomPath = (id: string) => `/rooms/${encodeURIComponent(id)}`;
const libraryProvider = "com.plexapp.plugins.library";

const get = (ctx: PlexContext, session: Session, id: string) =>
  requestJson("Load Watch Together room", url(ctx, roomPath(id)), OneRoom, opts(ctx, session));

/**
 * A room everybody else has left. Plex keeps listing it to the last one in it until they leave too,
 * or it expires. In one that somebody else made there is nothing to join any more.
 */
const isAbandoned = (room: Room, session: Session) =>
  room.createdBy !== undefined &&
  room.createdBy !== session.user.id &&
  room.users.every((user) => user.id === session.user.id);

/** Who made the room. The emulator does not say, and lists the host first. */
export const hostId = (room: Room) => room.createdBy ?? room.users[0]?.id;

/** Direct `together.plex.tv` room CRUD. No Multiplex service sits in between. */
export const Together = {
  /** `server://<machineIdentifier>/com.plexapp.plugins.library<key>`, as Plex clients name it. */
  sourceUri: (machineIdentifier: string, key: string) =>
    `server://${machineIdentifier}/${libraryProvider}${key}`,

  /** Machine ID and server-relative key; the library provider segment is optional on input. */
  parseSourceUri: (uri: string) => {
    const match = /^server:\/\/([^/]+)(?:\/com\.plexapp\.plugins\.library)?(\/[^/\\].*)$/.exec(uri);
    return match?.[1] && match[2] ? { machineIdentifier: match[1], key: match[2] } : undefined;
  },

  create: (ctx: PlexContext, session: Session, input: RoomInput) =>
    requestJson("Create Watch Together room", url(ctx, "/rooms"), OneRoom, {
      ...opts(ctx, session),
      method: "POST",
      body: input,
    }),

  list: (ctx: PlexContext, session: Session) =>
    requestJson(
      "List Watch Together rooms",
      url(ctx, "/rooms"),
      S.Struct({ rooms: S.Array(S.Unknown) }),
      opts(ctx, session),
    ).pipe(
      Effect.map((r) =>
        Lenient.each(decodeRoom, r.rooms).filter((room) => !isAbandoned(room, session)),
      ),
    ),

  get,

  /** `POST /rooms/{id}/invite`: the host adds Plex friends (by Plex user ID) to an existing room. */
  inviteUsers: (
    ctx: PlexContext,
    session: Session,
    roomId: string,
    users: readonly number[],
  ): Effect.Effect<void, RequestError> =>
    requestVoid("Invite friends to Watch Together room", url(ctx, `${roomPath(roomId)}/invite`), {
      ...opts(ctx, session),
      method: "POST",
      body: { users },
    }),

  /**
   * Live `together.plex.tv` has no join endpoint: joining is opening SyncPlay for the room.
   * Only the emulator tracks membership over `POST /rooms/:id/join`.
   */
  join: (ctx: PlexContext, session: Session, id: string) =>
    ctx.endpoints.kind === "Emulator"
      ? requestJson("Join Watch Together room", url(ctx, `${roomPath(id)}/join`), OneRoom, {
          ...opts(ctx, session),
          method: "POST",
        })
      : get(ctx, session, id),

  /**
   * Takes this account out of a room for good, whoever made it. The others keep the room, which ends
   * with the last of them. Whoever is out already is told 403 or 404, and has what they wanted.
   */
  leave: (ctx: PlexContext, session: Session, id: string): Effect.Effect<void, RequestError> =>
    requestVoid("Leave Watch Together room", url(ctx, roomPath(id)), {
      ...opts(ctx, session),
      method: "DELETE",
    }).pipe(
      Effect.catchIf(
        (error) =>
          error instanceof HttpStatusError && (error.status === 403 || error.status === 404),
        () => Effect.void,
      ),
    ),

  /**
   * SyncPlay endpoint for a room, honoring its advertised `syncplayHost` / `syncplayPort` only
   * when they stay on `*.plex.tv` or `*.syncplay.plex.services` (live) or on the configured
   * emulator origin.
   */
  syncplayUrl: (ctx: PlexContext, room: Room): Result.Result<string, SyncPlayError> => {
    const endpoint = new URL(ctx.endpoints.syncplay);
    const host = room.syncplayHost ?? endpoint.hostname;
    const port = room.syncplayPort === undefined ? endpoint.port : String(room.syncplayPort);
    const refuse = (why: string) =>
      Result.fail(
        new SyncPlayError({
          reason: "UnsafeEndpoint",
          message:
            "This room is at an address that Multiplex does not trust, so nothing was sent there. Ask the host to create the room again.",
          detail: `Room ${room.id} is at ${host}:${port}, which ${why}`,
        }),
      );
    if (!/^[a-z0-9.-]+$/i.test(host) || !/^\d{0,5}$/.test(port))
      return refuse("is not a valid host and port");
    endpoint.hostname = host;
    endpoint.port = port;
    if (endpoint.hostname !== host.toLowerCase()) return refuse("is not a valid host");
    if (ctx.endpoints.kind === "Live")
      return endpoint.hostname === "syncplay.plex.tv" ||
        endpoint.hostname.endsWith(".plex.tv") ||
        endpoint.hostname.endsWith(".syncplay.plex.services")
        ? Result.succeed(endpoint.href)
        : refuse("is not a Plex SyncPlay host");
    const origin = new URL(ctx.endpoints.origin);
    return endpoint.hostname === origin.hostname && endpoint.port === origin.port
      ? Result.succeed(endpoint.href)
      : refuse(`is not the configured emulator (${origin.host})`);
  },
} as const;
