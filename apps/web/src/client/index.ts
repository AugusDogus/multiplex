import { Effect } from "effect";
import { Auth, type Session } from "./auth";
import type { PlexContext } from "./config";
import { Discovery, type VerifiedServer } from "./discovery";
import { Library, type MediaItem } from "./library";
import { type MediaEnvironment, planPlayback } from "./playback";
import { connectSyncPlay } from "./syncplay/session";
import { type Room, type RoomInput, Together } from "./together";

/**
 * One browser's view of Plex: every call goes straight to plex.tv, the media server,
 * together.plex.tv or SyncPlay, as configured by `ctx.endpoints`. There is no Multiplex hop.
 */
export function createWebClient(ctx: PlexContext) {
  return {
    ctx,
    createPin: () => Auth.createPin(ctx),
    waitForToken: (pinId: number, options = { intervalMs: 1000, timeoutMs: 15 * 60_000 }) =>
      Auth.waitForToken(ctx, pinId, options),
    signIn: (token: string) => Auth.signIn(ctx, token),
    discover: (session: Session) => Discovery.firstServer(ctx, session.token),
    libraries: (server: VerifiedServer) => Library.all(ctx, server),
    item: (server: VerifiedServer, key: string) => Library.item(ctx, server, key),
    children: (server: VerifiedServer, ratingKey: string) =>
      Library.children(ctx, server, ratingKey),
    channels: (server: VerifiedServer) => Library.channels(ctx, server),
    plan: (
      server: VerifiedServer,
      item: MediaItem,
      env: MediaEnvironment,
      options: Parameters<typeof planPlayback>[4],
    ) => planPlayback(ctx, server, item, env, options),
    rooms: {
      create: (session: Session, input: RoomInput) => Together.create(ctx, session, input),
      list: (session: Session) => Together.list(ctx, session),
      get: (session: Session, id: string) => Together.get(ctx, session, id),
      join: (session: Session, id: string) => Together.join(ctx, session, id),
      leave: (session: Session, id: string) => Together.leave(ctx, session, id),
      remove: (session: Session, id: string) => Together.remove(ctx, session, id),
    },
    syncplay: (
      session: Session,
      room: Room,
      options: { readonly chatMax: number; readonly localPositionMs?: () => number | undefined },
    ) =>
      Effect.fromResult(Together.syncplayUrl(ctx, room)).pipe(
        Effect.flatMap((url) =>
          connectSyncPlay({
            url,
            // Live SyncPlay never receives the Plex token; only the emulator checks membership.
            ...(ctx.endpoints.kind === "Emulator" ? { token: session.token } : {}),
            room: room.id,
            username: session.user.username,
            ...options,
          }),
        ),
      ),
  } as const;
}

export type WebClient = ReturnType<typeof createWebClient>;
