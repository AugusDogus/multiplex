import { Effect } from "effect";
import { Activity, type PlayFilter } from "./activity";
import { makeServerAccess, withAccess, withAccessNow } from "./access";
import { Auth, type Session } from "./auth";
import { Browse, type BrowseFilter, type BrowseQuery } from "./browse";
import { Cast } from "./cast";
import type { PlexContext } from "./config";
import { Discovery, type VerifiedServer } from "./discovery";
import { Guide, type GuideWindow } from "./guide";
import { Friends, Home, type HomeUser } from "./home";
import {
  type Channel,
  Library,
  type LibrarySection,
  type MediaItem,
  type TimelineReport,
} from "./library";
import {
  type MediaEnvironment,
  type PlanOptions,
  Playback,
  planPlayback,
  type TranscodeSession,
} from "./playback";
import { type PinAction, type PinnedSource, SidebarPins } from "./pinnedSources";
import { type Playlist, Playlists, type PlaylistStep } from "./playlists";
import { type SubtitlePlan, Subtitles } from "./subtitles";
import { SeatName } from "./syncplay/seatName";
import { connectSyncPlay } from "./syncplay/session";
import { type Room, type RoomInput, Together } from "./together";
import { Watchlist } from "./watchlist";

/**
 * One browser's view of Plex: every call goes straight to plex.tv, the media server,
 * together.plex.tv or SyncPlay, as configured by `ctx.endpoints`. There is no Multiplex hop.
 */
export function createWebClient(given: PlexContext) {
  const ctx = { ...given, access: given.access ?? makeServerAccess() };
  /** For what puts the token of a server into more than one request, or into an address. */
  const on = <A, E>(server: VerifiedServer, run: (server: VerifiedServer) => Effect.Effect<A, E>) =>
    withAccess(ctx, server).pipe(Effect.flatMap(run));
  return {
    ctx,
    createPin: (options?: { readonly strong?: boolean }) => Auth.createPin(ctx, options),
    waitForToken: (
      pinId: number,
      options: {
        readonly intervalMs?: number;
        readonly timeoutMs?: number;
        readonly code?: string;
      } = {},
    ) =>
      Auth.waitForToken(ctx, pinId, {
        intervalMs: options.intervalMs ?? 1000,
        timeoutMs: options.timeoutMs ?? 15 * 60_000,
        ...(options.code === undefined ? {} : { code: options.code }),
      }),
    signIn: (token: string) => Auth.signIn(ctx, token),
    discover: (session: Session) => Discovery.firstServer(ctx, session.token),
    /** Connect to the preferred server, else the first that answers; the others follow. */
    openServer: (session: Pick<Session, "token">, options?: Parameters<typeof Discovery.open>[2]) =>
      Discovery.open(ctx, session.token, options),
    libraries: (server: VerifiedServer) => Library.all(ctx, server),
    /** The libraries of a server that has said which it has, with their items. */
    filled: (server: VerifiedServer, sections: readonly LibrarySection[]) =>
      Library.filled(ctx, server, sections),
    /** One light request: which libraries a server has, without their items. */
    sections: (server: VerifiedServer) => Library.sections(ctx, server),
    /** A page of a section, narrowed and sorted as the viewer asked. */
    page: (
      server: VerifiedServer,
      sectionKey: string,
      options: { readonly start: number; readonly size: number; readonly query: BrowseQuery },
    ) => Browse.page(ctx, server, sectionKey, options),
    libraryPivots: (server: VerifiedServer) => Browse.pivots(ctx, server),
    browseTypes: (server: VerifiedServer, sectionKey: string) =>
      Browse.types(ctx, server, sectionKey),
    filterValues: (server: VerifiedServer, filter: BrowseFilter) =>
      Browse.values(ctx, server, filter),
    categories: (server: VerifiedServer, sectionKey: string) =>
      Browse.categories(ctx, server, sectionKey),
    homeHubs: (server: VerifiedServer) => Browse.homeHubs(ctx, server),
    hubPage: (
      server: VerifiedServer,
      key: string,
      options: { readonly start: number; readonly size: number },
    ) => Browse.hubPage(ctx, server, key, options),
    /** What each channel airs in a window of time. */
    guide: (server: VerifiedServer, channels: readonly Channel[], window: GuideWindow) =>
      Guide.load(ctx, server, channels, window),
    /** Has the server fetch the guide of these channels again. */
    reloadGuide: (server: VerifiedServer, channels: readonly Channel[]) =>
      Guide.reload(ctx, server, channels),
    item: (server: VerifiedServer, key: string) => Library.item(ctx, server, key),
    details: (server: VerifiedServer, ratingKey: string) => Library.details(ctx, server, ratingKey),
    children: (server: VerifiedServer, ratingKey: string) =>
      Library.children(ctx, server, ratingKey),
    songs: (server: VerifiedServer, artistKey: string) => Library.songs(ctx, server, artistKey),
    /** Everything in these libraries with one person in it. */
    appearances: (server: VerifiedServer, person: string, libraries: readonly LibrarySection[]) =>
      Cast.appearances(ctx, server, person, libraries),
    personPicture: (server: VerifiedServer, person: string, title: MediaItem) =>
      Cast.picture(ctx, server, person, title),
    /** What is in progress on a server, or only in the libraries with these keys. */
    continueWatching: (server: VerifiedServer, sectionKeys?: readonly string[]) =>
      Library.continueWatching(ctx, server, sectionKeys),
    removeFromContinueWatching: (server: VerifiedServer, ratingKey: string) =>
      Library.removeFromContinueWatching(ctx, server, ratingKey),
    sectionHubs: (server: VerifiedServer, sectionKey: string, count?: number) =>
      Library.sectionHubs(ctx, server, sectionKey, count),
    collections: (server: VerifiedServer, sectionKey: string) =>
      Library.collections(ctx, server, sectionKey),
    collectionItems: (server: VerifiedServer, ratingKey: string) =>
      Library.collectionItems(ctx, server, ratingKey),
    collectionOf: (server: VerifiedServer, ratingKey: string, items: readonly MediaItem[]) =>
      Library.collectionOf(ctx, server, ratingKey, items),
    playlists: (server: VerifiedServer) => Playlists.list(ctx, server),
    playlist: (server: VerifiedServer, ratingKey: string) => Playlists.get(ctx, server, ratingKey),
    playlistItems: (server: VerifiedServer, ratingKey: string) =>
      Playlists.items(ctx, server, ratingKey),
    createPlaylist: (server: VerifiedServer, title: string, item: MediaItem) =>
      Playlists.create(ctx, server, title, item),
    addToPlaylist: (server: VerifiedServer, playlist: Playlist, item: MediaItem) =>
      Playlists.add(ctx, server, playlist, item),
    renamePlaylist: (server: VerifiedServer, playlist: Playlist, title: string) =>
      Playlists.rename(ctx, server, playlist, title),
    movePlaylistItem: (server: VerifiedServer, playlist: Playlist, step: PlaylistStep) =>
      Playlists.move(ctx, server, playlist, step),
    removePlaylistItem: (server: VerifiedServer, playlist: Playlist, id: number) =>
      Playlists.removeItem(ctx, server, playlist, id),
    deletePlaylist: (server: VerifiedServer, playlist: Playlist) =>
      Playlists.remove(ctx, server, playlist),
    /** The account's Plex Discover watchlist; keys are Discover rating keys. */
    watchlist: (session: Pick<Session, "token">) => Watchlist.list(ctx, session.token),
    addToWatchlist: (session: Session, discoverKey: string) =>
      Watchlist.set(ctx, session.token, discoverKey, true),
    removeFromWatchlist: (session: Session, discoverKey: string) =>
      Watchlist.set(ctx, session.token, discoverKey, false),
    search: (server: VerifiedServer, query: string) => Library.search(ctx, server, query),
    xml: (server: VerifiedServer, ratingKey: string) =>
      on(server, (named) => Library.xml(ctx, named, ratingKey)),
    image: (server: VerifiedServer, href: string) =>
      on(server, (named) => Library.image(ctx, named, href)),
    download: (server: VerifiedServer, item: MediaItem) =>
      on(server, (named) => Library.download(ctx, named, item)),
    timeline: (server: VerifiedServer, report: TimelineReport) =>
      Library.timeline(ctx, server, report),
    timelineOnExit: (server: VerifiedServer, report: TimelineReport) =>
      Library.timelineOnExit(ctx, withAccessNow(ctx, server), report),
    subtitles: (server: VerifiedServer, plan: Extract<SubtitlePlan, { readonly kind: "Client" }>) =>
      on(server, (named) => Subtitles.load(ctx, named, plan)),
    home: {
      users: (session: Pick<Session, "token">) => Home.users(ctx, session.token),
      switchUser: (session: Pick<Session, "token">, user: HomeUser, pin?: string) =>
        Home.switchUser(ctx, session.token, user, pin),
    },
    friends: (session: Session) => Friends.list(ctx, session.token),
    /** The account's synced sidebar pins (clients.plex.tv `sidebarSettings.pinnedSources`). */
    getPinnedSources: (session: Pick<Session, "token">) => SidebarPins.get(ctx, session.token),
    togglePinnedSource: (session: Session, source: PinnedSource, action: PinAction) =>
      SidebarPins.toggle(ctx, session.token, source, action),
    scrobble: (server: VerifiedServer, ratingKey: string) =>
      Library.scrobble(ctx, server, ratingKey),
    unscrobble: (server: VerifiedServer, ratingKey: string) =>
      Library.unscrobble(ctx, server, ratingKey),
    selectStreams: (
      server: VerifiedServer,
      partId: number,
      choice: Parameters<typeof Library.selectStreams>[3],
    ) => Library.selectStreams(ctx, server, partId, choice),
    channels: (server: VerifiedServer) => Library.channels(ctx, server),
    /** Tunes a channel; `id` opens one already tuned again under the name it has. */
    liveStream: (server: VerifiedServer, channel: Channel, options?: { readonly id?: string }) =>
      on(server, (named) => Library.liveStream(ctx, named, channel, options)),
    /** What only the owner of a server may ask it, apart from `history`, which has their own plays. */
    activity: {
      playing: (server: VerifiedServer) => Activity.playing(ctx, server),
      viewers: (server: VerifiedServer) => Activity.viewers(ctx, server),
      history: (
        server: VerifiedServer,
        options: PlayFilter & { readonly start: number; readonly size: number },
      ) => Activity.history(ctx, server, options),
      top: (server: VerifiedServer, days: number) => Activity.top(ctx, server, days),
    },
    plan: (
      server: VerifiedServer,
      item: MediaItem,
      env: MediaEnvironment,
      options: PlanOptions,
      /** Runs first when the server makes the stream, which reads the tracks it has selected. */
      beforeStream: ReturnType<typeof Library.selectStreams> | Effect.Effect<void> = Effect.void,
    ) =>
      on(server, (named) =>
        planPlayback(ctx, named, item, env, options).pipe(
          Effect.tap((intent) => (intent.kind === "Hls" ? beforeStream : Effect.void)),
          Effect.flatMap((intent) => Playback.decide(ctx, named, item, intent)),
        ),
      ),
    stopTranscode: (
      server: VerifiedServer,
      session: TranscodeSession,
      options: { readonly keepalive?: boolean } = {},
    ) => Playback.stopTranscode(withAccessNow(ctx, server), ctx.identity, session, options),
    rooms: {
      create: (session: Session, input: RoomInput) => Together.create(ctx, session, input),
      list: (session: Session) => Together.list(ctx, session),
      get: (session: Session, id: string) => Together.get(ctx, session, id),
      invite: (session: Session, id: string, users: readonly number[]) =>
        Together.inviteUsers(ctx, session, id, users),
      join: (session: Session, id: string) => Together.join(ctx, session, id),
      leave: (session: Session, id: string) => Together.leave(ctx, session, id),
    },
    syncplay: (
      session: Session,
      room: Room,
      options: { readonly localPositionMs?: () => number | undefined } = {},
    ) =>
      Effect.fromResult(Together.syncplayUrl(ctx, room)).pipe(
        Effect.flatMap((url) =>
          connectSyncPlay({
            url,
            // Live SyncPlay never receives the Plex token; only the emulator checks membership.
            ...(ctx.endpoints.kind === "Emulator" ? { token: session.token } : {}),
            room: room.id,
            username: SeatName.of(session.user.id, ctx.identity),
            ...(room.sourceUri === undefined ? {} : { sourceUri: room.sourceUri }),
            ...options,
          }),
        ),
      ),
  } as const;
}

export type WebClient = ReturnType<typeof createWebClient>;
