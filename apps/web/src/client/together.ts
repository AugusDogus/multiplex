import { Effect, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { Session } from "./auth";
import type { RequestError } from "./errors";
import { requestJson, requestVoid } from "./http";

export const RoomUser = S.Struct({ id: S.Int, title: S.String });

export const Room = S.Struct({
  id: S.String,
  title: S.String,
  type: S.optionalKey(S.String),
  sourceUri: S.optionalKey(S.String),
  syncplayHost: S.optionalKey(S.String),
  syncplayPort: S.optionalKey(S.Int),
  users: S.Array(RoomUser),
});
export type Room = typeof Room.Type;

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
  requestJson("Load Watch Together room", url(ctx, roomPath(id)), Room, opts(ctx, session));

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
    requestJson("Create Watch Together room", url(ctx, "/rooms"), Room, {
      ...opts(ctx, session),
      method: "POST",
      body: input,
    }),

  list: (ctx: PlexContext, session: Session) =>
    requestJson(
      "List Watch Together rooms",
      url(ctx, "/rooms"),
      S.Struct({ rooms: S.Array(Room) }),
      opts(ctx, session),
    ).pipe(Effect.map((r) => r.rooms)),

  get,

  /**
   * Live `together.plex.tv` has no join endpoint: joining is opening SyncPlay for the room.
   * Only the emulator tracks membership over `POST /rooms/:id/join`.
   */
  join: (ctx: PlexContext, session: Session, id: string) =>
    ctx.endpoints.kind === "Emulator"
      ? requestJson("Join Watch Together room", url(ctx, `${roomPath(id)}/join`), Room, {
          ...opts(ctx, session),
          method: "POST",
        })
      : get(ctx, session, id),

  leave: (ctx: PlexContext, session: Session, id: string): Effect.Effect<void, RequestError> =>
    ctx.endpoints.kind === "Emulator"
      ? requestVoid("Leave Watch Together room", url(ctx, `${roomPath(id)}/leave`), {
          ...opts(ctx, session),
          method: "POST",
        })
      : Effect.void,

  /** SyncPlay endpoint for a room, honoring its advertised `syncplayHost` / `syncplayPort`. */
  syncplayUrl: (ctx: PlexContext, room: Room) => {
    const endpoint = new URL(ctx.endpoints.syncplay);
    if (room.syncplayHost) endpoint.hostname = room.syncplayHost;
    if (room.syncplayPort !== undefined) endpoint.port = String(room.syncplayPort);
    return endpoint.href;
  },

  remove: (ctx: PlexContext, session: Session, id: string) =>
    requestVoid("Delete Watch Together room", url(ctx, roomPath(id)), {
      ...opts(ctx, session),
      method: "DELETE",
    }),
} as const;
