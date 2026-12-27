import { Effect, Fiber, Option, Result } from "effect";
import { Command, Copy, Play, Users } from "lucide-react";
import { memo, type ReactNode, useCallback, useEffect, useMemo, useRef, useState } from "react";
import { flushSync } from "react-dom";
import { Auth, type Pin, type Session } from "../client/auth";
import { ClientIdentity, Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import type { HomeUser } from "../client/home";
import { createWebClient, type WebClient } from "../client/index";
import { type Channel, Library, MediaKind, type MediaItem } from "../client/library";
import { type PinAction, type PinnedSource, SidebarPins } from "../client/pinnedSources";
import type { SyncPlaySession } from "../client/syncplay/session";
import { hostId, type Room as RoomData, Together } from "../client/together";
import { Watchlist, type WatchlistEntry } from "../client/watchlist";
import { Badge } from "../components/ui/badge";
import { Button } from "../components/ui/button";
import {
  Dialog,
  DialogDescription,
  DialogHeader,
  DialogPopup,
  DialogTitle,
} from "../components/ui/dialog";
import { SidebarInset, SidebarProvider } from "../components/ui/sidebar";
import { AddToPlaylistDialog } from "../components/v1/AddToPlaylistDialog";
import { AppHeader, type AppHeaderBreadcrumb } from "../components/v1/AppHeader";
import { AppSidebar } from "../components/v1/AppSidebar";
import { LibraryHeaderDropdown } from "../components/v1/LibraryPickerDrawer";
import { LibraryPivotTabs } from "../components/v1/LibraryPivotTabs";
import { LoginForm } from "../components/v1/LoginForm";
import { MediaInfoDialog } from "../components/v1/MediaInfoDialog";
import { MobileNav } from "../components/v1/MobileNav";
import { OfflineBanner } from "../components/v1/OfflineBanner";
import { SettingsView } from "../components/v1/SettingsView";
import { type ThemeMode, useTheme } from "../lib/themes/use-theme";
import { CatalogCache, type Ready } from "./catalogCache";
import { CommandPalette, ShortcutsDialog } from "./CommandPalette";
import { Details, isListed } from "./Details";
import { type Catalog, Home, type HomeProps, type WatchlistState, WatchlistTile } from "./Home";
import { LibraryTabs, LibraryView, ListView } from "./LibraryView";
import { GridSkelly, ListSkelly, LoadingShell, Spinner } from "./Loading";
import { type Found, Palette, type PaletteAction } from "./palette";
import { PageActions } from "./pageActions";
import { gridClass, PagedGrid } from "./PagedGrid";
import { Invite } from "./People";
import { PosterActionsProvider } from "./posterActions";
import { release } from "./liveChannel";
import { preloadEngine } from "./preloadEngine";
import { type Destination, Route } from "./router";
import { describe, runCancellable, runResult } from "./run";
import { RoomLinks } from "./roomLinks";
import { ServerGroups, useServerLibraries } from "./serverLibraries";
import { ServerImages } from "./serverImages";
import { CatalogScope, type SavedSession, SessionFingerprint, Storage } from "./storage";
import {
  type Planned,
  type PositionProbe,
  prepare,
  prepareLive,
  SoloPlayer,
  TogetherSession,
} from "./Watch";

type Screen =
  | { readonly kind: "Connect"; readonly error: string | null }
  | {
      readonly kind: "Linking";
      readonly client: WebClient;
      readonly pin: Pin;
      readonly authUrl?: string | undefined;
    }
  /** A verified sign-in with no catalog snapshot yet: the neutral Home skeleton. */
  | { readonly kind: "Loading"; readonly label: string }
  /** `Cached` paints the last snapshot while the live catalog loads; `Live` is what Plex said. */
  | { readonly kind: "Ready"; readonly ready: Ready; readonly freshness: "Cached" | "Live" };

type Joined = {
  readonly room: RoomData;
  readonly sync: SyncPlaySession;
  readonly item: MediaItem;
  readonly probe: PositionProbe;
  /** The server the room's item plays from; may differ from the one being browsed. */
  readonly server: VerifiedServer;
};

/** The page under any item, player or room. */
type View = Exclude<Route, { readonly kind: "Item" | "Watch" | "Room" }>;

/** What sits over the view and has its own address (`/item`, `/watch`, `/room`). */
type Stage =
  | { readonly kind: "None" }
  | { readonly kind: "Details"; readonly item: MediaItem }
  | { readonly kind: "Playing"; readonly planned: Planned }
  | { readonly kind: "Together"; readonly joined: Joined };

/** Panels without an address: they open over whatever page is showing. */
type Modal =
  | { readonly kind: "None" }
  | { readonly kind: "Palette" }
  | { readonly kind: "Shortcuts" }
  | { readonly kind: "Invite"; readonly item: MediaItem }
  | { readonly kind: "Info"; readonly item: MediaItem }
  | { readonly kind: "Playlist"; readonly item: MediaItem }
  | { readonly kind: "Settings" };

type PinSaving =
  | { readonly kind: "Idle" }
  /** Section keys repeat across servers, so the whole pin says which library is saving. */
  | { readonly kind: "Saving"; readonly source: PinnedSource };

/** Settles once the latest transition has drawn its page, which is after its address changed. */
let pageDrawn: Promise<void> = Promise.resolve();

function runViewTransition(update: () => void) {
  if (
    typeof document === "undefined" ||
    typeof document.startViewTransition !== "function" ||
    (typeof window !== "undefined" && window.matchMedia("(prefers-reduced-motion: reduce)").matches)
  ) {
    update();
    return;
  }
  try {
    const transition = document.startViewTransition(() => {
      flushSync(update);
    });
    pageDrawn = transition.updateCallbackDone.catch(() => undefined);
  } catch {
    update();
  }
}

/** Why a sign-in could not be loaded; only `Rejected` means the token itself is no good. */
type LoadFailure = { readonly kind: "Rejected" | "Unavailable"; readonly message: string };

const defaultEmulator = "http://127.0.0.1:32401";
const home: View = { kind: "Home" };
const idle: Stage = { kind: "None" };
const closed: Modal = { kind: "None" };
const unknownWatchlist: WatchlistState = { kind: "Unknown" };

function makeClient(endpoints: Endpoints) {
  return createWebClient({ endpoints, identity: ClientIdentity.make(Storage.clientIdentifier()) });
}

const endpointsOf = (saved: SavedSession) =>
  saved.mode === "Live" ? Endpoints.live() : Endpoints.emulator(saved.origin);

/** What the account keeps on plex.tv, whichever server it browses: its pins and watchlist. */
const loadAccount = (client: WebClient, session: Pick<Session, "token">) =>
  Effect.all(
    [
      Effect.result(client.getPinnedSources(session)),
      client.watchlist(session).pipe(Effect.timeoutOption("2 seconds"), Effect.result),
    ],
    { concurrency: 2 },
  );

/**
 * Libraries are required; Live TV, Continue Watching and the account's synced pins are
 * optional, so a server or plex.tv hiccup there never blocks browsing.
 */
function loadCatalog(
  client: WebClient,
  server: VerifiedServer,
  /** {@link loadAccount}, perhaps already under way. */
  account: ReturnType<typeof loadAccount>,
  /** Pins are account-wide, so what is already shown outlives a failed re-read. */
  knownPins: readonly PinnedSource[] = [],
) {
  return Effect.all(
    [
      client.libraries(server),
      Effect.result(client.channels(server)),
      Effect.result(client.continueWatching(server)),
      Effect.result(client.homeHubs(server)),
      account,
    ],
    { concurrency: 5 },
  ).pipe(
    Effect.map(([libraries, channels, resume, hubs, [pins, wl]]) => {
      const watchlistEntries = Result.isSuccess(wl) ? Option.getOrUndefined(wl.success) : undefined;
      const catalog: Catalog = {
        server,
        libraries,
        channels: Result.getOrElse(channels, () => []),
        continueWatching: Result.getOrElse(resume, () => []),
        // Without them Home falls back to what each library added last.
        hubs: Result.getOrElse(hubs, () => []),
        pinned: Result.getOrElse(pins, () => knownPins),
        ...(watchlistEntries === undefined ? {} : { watchlist: watchlistEntries }),
      };
      // Say what is missing instead of failing the whole sign-in.
      const notices = [
        ...(Result.isFailure(channels)
          ? [`Live TV guide unavailable: ${describe(channels.failure)}`]
          : []),
        ...(Result.isFailure(resume)
          ? [`Continue Watching unavailable: ${describe(resume.failure)}`]
          : []),
        ...(Result.isFailure(pins) && knownPins.length === 0
          ? [
              `Pinned libraries unavailable: ${describe(pins.failure)} Every library is still in Library.`,
            ]
          : []),
      ];
      return { catalog, notice: notices.length > 0 ? notices.join(" ") : null };
    }),
  );
}

const unavailable = (error: { readonly message: string }): LoadFailure => ({
  kind: "Unavailable",
  message: describe(error),
});

function load(client: WebClient, token: string) {
  const account = client.signIn(token).pipe(
    // Only plex.tv refusing the token itself (401) means the saved sign-in is dead.
    Effect.catchTag("HttpStatusError", (error) =>
      Effect.fail<LoadFailure>({
        kind: error.status === 401 ? "Rejected" : "Unavailable",
        message: describe(error),
      }),
    ),
    Effect.catchTags({
      NetworkError: (e) => Effect.fail(unavailable(e)),
      DecodeError: (e) => Effect.fail(unavailable(e)),
    }),
  );
  const library = Effect.gen(function* () {
    const saved = yield* Effect.forkChild(loadAccount(client, { token }));
    const { server, servers } = yield* client.openServer({ token }, Storage.server());
    const everyServer = Effect.runPromise(servers);
    const { catalog, notice } = yield* loadCatalog(client, server, Fiber.join(saved));
    // Usually all have answered by now; an offline one is not worth waiting for.
    const answered = yield* Effect.promise(() => Promise.race([everyServer, [server]]));
    return { catalog, notice, answered, everyServer };
  }).pipe(Effect.mapError(unavailable));
  // Both only need the token, so neither waits for the other. A failed library is held back until
  // the account has answered, which alone says whether the sign-in is dead.
  return Effect.all([account, Effect.result(library)], { concurrency: 2 }).pipe(
    Effect.flatMap(([session, opened]) =>
      Effect.fromResult(opened).pipe(
        Effect.map(({ catalog, notice, answered, everyServer }) => {
          const ready: Ready = { client, session, servers: answered, catalog };
          return { ready, notice, everyServer };
        }),
      ),
    ),
  );
}

const rejectedMessage = (failure: LoadFailure) =>
  `Plex no longer accepts this browser's saved sign-in (${failure.message}). You were signed out here; nothing on your server changed. Sign in again to continue.`;

function save(endpoints: Endpoints, token: string) {
  Storage.saveSession(
    endpoints.kind === "Live"
      ? { mode: "Live", token }
      : { mode: "Emulator", origin: endpoints.origin, token },
  );
}

/**
 * The first frame, decided synchronously from storage so a signed-in reload never paints the
 * Connect screen: the cached catalog when there is one, else the neutral skeleton.
 */
function boot(): Screen {
  const saved = Storage.session();
  if (saved === undefined) return { kind: "Connect", error: null };
  const snapshot = Storage.cachedCatalog(
    CatalogScope.of(saved),
    SessionFingerprint.of(saved.token),
  );
  if (snapshot === undefined) return { kind: "Loading", label: "Loading your Plex library" };
  const ready = CatalogCache.restore(makeClient(endpointsOf(saved)), saved, snapshot);
  return { kind: "Ready", ready, freshness: "Cached" };
}

const freshEnough = (pin: Pin, requestedAt: number) => {
  const now = Date.now();
  if (now - requestedAt >= 5 * 60 * 1000) return false;
  if (pin.expiresAt !== undefined && Date.parse(pin.expiresAt) - now <= 60_000) return false;
  return true;
};

function openPlexAuthPopup(url: string): Window | null {
  const width = 620;
  const height = 740;
  const left = Math.max(0, Math.round(window.screenX + (window.outerWidth - width) / 2));
  const top = Math.max(0, Math.round(window.screenY + (window.outerHeight - height) / 2));
  return window.open(
    url,
    "multiplex-plex-auth",
    `popup=yes,width=${width},height=${height},left=${left},top=${top}`,
  );
}

const currentRoute = () => Route.parse(window.location.href);

/** The account and server an optimistic change was made under. */
type Owner = { readonly token: string; readonly machineIdentifier: string };

const ownerOf = (ready: Ready): Owner => ({
  token: ready.session.token,
  machineIdentifier: ready.catalog.server.machineIdentifier,
});

/**
 * Whether `ready` is still the account and server `owner` names. A late answer for another Plex
 * Home profile or server is dropped instead of being written over what is shown now.
 */
const owns = (ready: Ready | undefined, owner: Owner) =>
  ready !== undefined &&
  ready.session.token === owner.token &&
  ready.catalog.server.machineIdentifier === owner.machineIdentifier;

/** `row` with `item` put back at `index`, unless it is already there again. */
const reinsert = (row: readonly MediaItem[], item: MediaItem, index: number) =>
  row.some((i) => i.ratingKey === item.ratingKey)
    ? row
    : [...row.slice(0, index), item, ...row.slice(index)];

/** The view a route is drawn over: its own destination, else Home. */
function viewOf(route: Route | undefined): View {
  if (
    route === undefined ||
    route.kind === "Item" ||
    route.kind === "Watch" ||
    route.kind === "Room"
  )
    return home;
  return route;
}

function routeOf(view: View, stage: Stage): Route {
  switch (stage.kind) {
    case "Details":
      return { kind: "Item", ratingKey: stage.item.ratingKey };
    case "Playing":
      return { kind: "Watch", ratingKey: stage.planned.item.ratingKey };
    case "Together":
      return { kind: "Room", roomId: stage.joined.room.id };
    case "None":
      return view;
  }
}

/**
 * Record a route in the address bar. `push` adds a Back step (skipped when already there),
 * `replace` rewrites the current one. Routes whose keys cannot round-trip are not written.
 */
function write(route: Route, mode: "push" | "replace") {
  const path = Route.format(route);
  if (Route.parse(new URL(path, window.location.origin).href) === undefined) return;
  const depth = Route.depth(window.history.state);
  if (mode === "replace") window.history.replaceState(Route.state(depth), "", path);
  else if (`${window.location.pathname}${window.location.search}` !== path)
    window.history.pushState(Route.state(depth + 1), "", path);
}

const typing = (event: KeyboardEvent) =>
  event.target instanceof Element &&
  event.target.closest("input, textarea, select, [contenteditable]") !== null;

export function App() {
  const [screen, setScreen] = useState<Screen>(boot);
  const [view, setView] = useState<View>(() => viewOf(currentRoute()));
  /** The open item in full, which names its library and parents for the breadcrumbs. */
  const [detailed, setDetailed] = useState<MediaItem>();
  const [stage, setStage] = useState<Stage>(idle);
  const [modal, setModal] = useState<Modal>(closed);
  const [status, setStatus] = useState<string | null>(null);
  const [pinSaving, setPinSaving] = useState<PinSaving>({ kind: "Idle" });
  const [notice, setNotice] = useState<string | null>(() =>
    currentRoute() === undefined
      ? `Nothing lives at ${window.location.pathname}, so you are on Home instead.`
      : null,
  );
  const [linkAbort, setLinkAbort] = useState<AbortController | null>(null);
  const [signingIn, setSigningIn] = useState(false);
  const prefetchedPin = useRef<{
    readonly client: WebClient;
    readonly promise: Promise<Result.Result<Pin, Effect.Error<ReturnType<WebClient["createPin"]>>>>;
    pin: Pin | undefined;
    readonly requestedAt: number;
  } | null>(null);
  const [watchlist, setWatchlist] = useState<WatchlistState>(() =>
    screen.kind === "Ready" && screen.ready.catalog.watchlist !== undefined
      ? { kind: "Known", entries: screen.ready.catalog.watchlist }
      : unknownWatchlist,
  );
  /** Latest stage for teardown during navigation, and a counter that drops stale resolutions. */
  const stageRef = useRef(stage);
  stageRef.current = stage;
  /** The signed-in account and server as last rendered, to drop answers for ones since left. */
  const readyRef = useRef<Ready | undefined>(undefined);
  readyRef.current = screen.kind === "Ready" ? screen.ready : undefined;
  const navSeq = useRef(0);
  /** The room whose player was closed without leaving it, still seated over SyncPlay. */
  const [roomLinks] = useState(() => RoomLinks.make<Joined>());
  /** Bumped when this account's rooms may have changed, so room lists read them again. */
  const [roomsRevision, setRoomsRevision] = useState(0);
  const [progressRevision, setProgressRevision] = useState(0);
  /** Items seen this session by rating key, so Back/Forward reopen them without a fetch. */
  const known = useRef(new Map<string, MediaItem>());
  /** Applies an address to the Ready app; set during render so it always sees the latest state. */
  const onRoute = useRef<(route: Route | undefined, mode: "replace" | "none") => void>(() => {});
  /** What the page can do, as of the latest render, behind functions that never change. */
  const latestActions = useRef<PageActions | null>(null);
  const [pageActions] = useState(() => PageActions.through(latestActions));
  const posterActions = useMemo(
    () => ({
      isWatched: Library.isWatched,
      hasWatchProgress: Library.hasWatchProgress,
      isOnWatchlist: (item: MediaItem) => isListed(watchlist, item),
      onSetWatched: pageActions.onSetWatched,
      onToggleWatchlist: pageActions.onToggleWatchlist,
      onAddToPlaylist: pageActions.onAddToPlaylist,
      onGetInfo: pageActions.onGetInfo,
      revision: progressRevision,
    }),
    [pageActions, watchlist, progressRevision],
  );
  const routed = useRef(false);
  const booted = useRef(false);
  onRoute.current = () => {};

  // An unknown address falls back to Home instead of rendering a page that does not exist.
  useEffect(() => {
    if (currentRoute() === undefined) write(Route.home, "replace");
  }, []);

  useEffect(() => {
    // A page still being drawn would otherwise land on top of the one Back returned to.
    const listener = () => void pageDrawn.then(() => onRoute.current(currentRoute(), "none"));
    window.addEventListener("popstate", listener);
    return () => window.removeEventListener("popstate", listener);
  }, []);

  // Restore the address once per sign-in, on the first frame the app can draw it. A room waits
  // for the live server list, since it may play from a server the snapshot does not know.
  useEffect(() => {
    if (screen.kind !== "Ready" || routed.current) return;
    const route = currentRoute();
    if (route?.kind === "Room" && screen.freshness === "Cached") return;
    routed.current = true;
    onRoute.current(route, "replace");
  }, [screen]);

  // Sync watchlist from the loaded/cached catalog on the same frame to avoid mid-page CLS,
  // and only fall back to a background fetch if Discover was not yet populated for this token.
  const signedIn = screen.kind === "Ready" ? screen.ready : undefined;
  const watchlistClient = signedIn?.client;
  const watchlistSession = signedIn?.session;
  const catalogWatchlist = signedIn?.catalog.watchlist;
  useEffect(() => {
    if (watchlistClient === undefined || watchlistSession === undefined) {
      setWatchlist(unknownWatchlist);
      return;
    }
    if (catalogWatchlist !== undefined) {
      setWatchlist({ kind: "Known", entries: catalogWatchlist });
      return;
    }
    let cancelled = false;
    void runResult(watchlistClient.watchlist(watchlistSession)).then((result) => {
      if (!cancelled && Result.isSuccess(result))
        setWatchlist({ kind: "Known", entries: result.success });
    });
    return () => {
      cancelled = true;
    };
  }, [watchlistClient, watchlistSession?.token, catalogWatchlist]);

  // Counts pin changes, so a catalog read before the latest one never restores older pins.
  const pinEdits = useRef(0);
  /** Likewise for watchlist changes and a reload still under way. */
  const watchlistEdits = useRef(0);
  /** Rating keys removed from Continue Watching, for the same reason. */
  const removedKeys = useRef(new Set<string>());
  /** Numbers each refresh, and the newest one shown, so a slow older answer never replaces it. */
  const refreshes = useRef({ started: 0, shown: 0 });
  const serverLibraries = useServerLibraries(
    signedIn?.client,
    signedIn?.session.token,
    signedIn?.servers,
  );

  // The phone's Library button returns to the library last open on this server.
  const browsing = signedIn?.catalog.server.machineIdentifier;
  const openSection = view.kind === "Section" ? view.sectionKey : undefined;
  useEffect(() => {
    if (browsing !== undefined && openSection !== undefined)
      Storage.saveLibrary(browsing, openSection);
  }, [browsing, openSection]);

  const appearance = useTheme();
  const homeUsers = useHomeUsers(signedIn?.client, signedIn?.session);

  // Every catalog Plex confirms becomes the next reload's first frame.
  useEffect(() => {
    if (screen.kind === "Ready" && screen.freshness === "Live") CatalogCache.save(screen.ready);
  }, [screen]);

  // Eagerly prefetch a live Plex PIN while signed out so clicking "Sign in with Plex"
  // shows the code immediately without a loading screen.
  const isConnect = screen.kind === "Connect";
  useEffect(() => {
    if (!isConnect) {
      prefetchedPin.current = null;
      return;
    }
    if (new URLSearchParams(window.location.search).get("emulator") !== null) return;
    const existing = prefetchedPin.current;
    if (existing && Date.now() - existing.requestedAt < 5 * 60 * 1000) return;
    const client = makeClient(Endpoints.live());
    const promise = runResult(client.createPin({ strong: true }));
    const entry: {
      readonly client: WebClient;
      readonly promise: Promise<
        Result.Result<Pin, Effect.Error<ReturnType<WebClient["createPin"]>>>
      >;
      pin: Pin | undefined;
      readonly requestedAt: number;
    } = { client, promise, pin: undefined, requestedAt: Date.now() };
    prefetchedPin.current = entry;
    void promise.then((result) => {
      if (prefetchedPin.current === entry && Result.isSuccess(result)) entry.pin = result.success;
    });
  }, [isConnect]);

  /** Every server of the account, once the slowest has answered or timed out. */
  const everyServer = useRef<Promise<readonly VerifiedServer[]>>(Promise.resolve([]));
  /** Browse now on one server; the account's others join the list when they have answered. */
  const addServers = useCallback((token: string, servers: Promise<readonly VerifiedServer[]>) => {
    everyServer.current = servers;
    void servers.then((all) =>
      setScreen((now) =>
        now.kind === "Ready" && now.ready.session.token === token && now.ready.servers !== all
          ? { ...now, ready: { ...now.ready, servers: all } }
          : now,
      ),
    );
  }, []);

  const finish = useCallback(async (client: WebClient, token: string) => {
    setScreen({ kind: "Loading", label: "Loading your Plex library" });
    const result = await runResult(load(client, token));
    if (Result.isFailure(result)) {
      if (result.failure.kind === "Rejected") Storage.forget();
      setScreen({
        kind: "Connect",
        error:
          result.failure.kind === "Rejected"
            ? rejectedMessage(result.failure)
            : result.failure.message,
      });
      return;
    }
    save(client.ctx.endpoints, token);
    setNotice(result.success.notice);
    if (result.success.ready.catalog.watchlist !== undefined)
      setWatchlist({ kind: "Known", entries: result.success.ready.catalog.watchlist });
    setScreen({ kind: "Ready", ready: result.success.ready, freshness: "Live" });
    addServers(token, result.success.everyServer);
  }, []);

  /** Whatever this account was still opening must not land in the next one. */
  function dropPending() {
    navSeq.current += 1;
    setStatus(null);
  }

  /** Behind a cached first frame: load the live catalog silently and swap it in. */
  const revalidate = useCallback(async (client: WebClient, token: string) => {
    const pinEdit = pinEdits.current;
    const watchlistEdit = watchlistEdits.current;
    const result = await runResult(load(client, token));
    if (Result.isSuccess(result)) {
      if (readyRef.current?.session.token !== token) return;
      const { ready } = result.success;
      setNotice(result.success.notice);
      setScreen((current) => {
        if (current.kind !== "Ready" || current.ready.session.token !== token) return current;
        // What was read before the viewer's latest change must not undo it.
        const catalog = CatalogCache.refreshed(current.ready.catalog, ready.catalog, {
          pinsChanged: pinEdits.current !== pinEdit,
          watchlistChanged: watchlistEdits.current !== watchlistEdit,
          removed: removedKeys.current,
        });
        return { kind: "Ready", ready: { ...ready, catalog }, freshness: "Live" };
      });
      addServers(token, result.success.everyServer);
      return;
    }
    if (readyRef.current?.session.token !== token) return;
    if (result.failure.kind === "Rejected") {
      dropPending();
      Storage.forget();
      routed.current = false;
      setStage(idle);
      setModal(closed);
      setScreen({ kind: "Connect", error: rejectedMessage(result.failure) });
      return;
    }
    setNotice(
      `Could not refresh from Plex: ${result.failure.message} You are seeing what was here last time; reload to try again.`,
    );
  }, []);

  // Finish a same-tab Plex OAuth redirect if popup sign-in was blocked.
  const resumedAuth = useRef(false);
  useEffect(() => {
    if (resumedAuth.current) return;
    resumedAuth.current = true;
    const pending = Storage.pendingAuth();
    if (pending === undefined || Storage.session() !== undefined) return;
    Storage.savePendingAuth(null);
    const client = makeClient(Endpoints.live());
    const pin: Pin = { id: pending.id, code: pending.code, authToken: null };
    const authUrl = Auth.oauthUrl(client.ctx, pin, window.location.href);
    const abort = new AbortController();
    setLinkAbort(abort);
    setScreen({ kind: "Linking", client, pin, authUrl });
    void runCancellable(client.waitForToken(pin.id, { code: pin.code }), abort.signal).then(
      async (token) => {
        setLinkAbort(null);
        if (token === undefined) return;
        if (Result.isFailure(token)) setScreen({ kind: "Connect", error: describe(token.failure) });
        else await finish(client, token.success);
      },
    );
  }, [finish]);

  useEffect(() => {
    const saved = Storage.session();
    if (!saved || booted.current) return;
    booted.current = true;
    const client = screen.kind === "Ready" ? screen.ready.client : makeClient(endpointsOf(saved));
    if (screen.kind === "Ready") void revalidate(client, saved.token);
    else void finish(client, saved.token);
    // Boot only: later screens never re-read the saved session.
  }, []);

  // A kind the live catalog does not have (removed, or another server's) falls back to the
  // Library's first tab, so the address never names a tab that is not shown.
  const missingKind =
    screen.kind === "Ready" &&
    screen.freshness === "Live" &&
    view.kind === "Library" &&
    view.media !== null &&
    !LibraryTabs.available(screen.ready.catalog).includes(view.media)
      ? view.media
      : null;
  useEffect(() => {
    if (missingKind === null) return;
    setNotice(
      `This server has no ${MediaKind.label(missingKind)} library, so you are on its first one.`,
    );
    const fallback: View = { kind: "Library", media: null };
    setView(fallback);
    if (stageRef.current.kind === "None") write(fallback, "replace");
  }, [missingKind]);

  // Likewise a section key the live server has no drawable library for.
  const missingSection =
    screen.kind === "Ready" &&
    screen.freshness === "Live" &&
    view.kind === "Section" &&
    !LibraryTabs.has(screen.ready.catalog, view.sectionKey)
      ? view.sectionKey
      : null;
  useEffect(() => {
    if (missingSection === null) return;
    setNotice(
      `This server has no library ${missingSection} with anything to show, so you are on its first one.`,
    );
    const fallback: View = { kind: "Library", media: null };
    setView(fallback);
    if (stageRef.current.kind === "None") write(fallback, "replace");
  }, [missingSection]);

  // ⌘K / Ctrl K toggles the palette anywhere; `/` opens it and `?` lists shortcuts when not typing.
  const ready = screen.kind === "Ready";
  useEffect(() => {
    if (!ready) return;
    const listener = (event: KeyboardEvent) => {
      if ((event.metaKey || event.ctrlKey) && !event.altKey && event.key.toLowerCase() === "k") {
        event.preventDefault();
        setModal((m) => (m.kind === "Palette" ? closed : { kind: "Palette" }));
        return;
      }
      if (event.metaKey || event.ctrlKey || event.altKey || event.defaultPrevented || typing(event))
        return;
      if (event.key === "/") {
        event.preventDefault();
        setModal({ kind: "Palette" });
      } else if (event.key === "?") {
        event.preventDefault();
        setModal({ kind: "Shortcuts" });
      }
    };
    window.addEventListener("keydown", listener);
    return () => window.removeEventListener("keydown", listener);
  }, [ready]);

  async function link(endpoints: Endpoints) {
    if (signingIn) return;
    let client = makeClient(endpoints);
    let readyPin: Pin | undefined;

    if (endpoints.kind === "Live" && prefetchedPin.current !== null) {
      const cached = prefetchedPin.current;
      prefetchedPin.current = null;
      if (cached.pin !== undefined && freshEnough(cached.pin, cached.requestedAt)) {
        client = cached.client;
        readyPin = cached.pin;
      } else if (Date.now() - cached.requestedAt < 5 * 60 * 1000) {
        setSigningIn(true);
        const awaited = await cached.promise;
        setSigningIn(false);
        if (Result.isSuccess(awaited) && freshEnough(awaited.success, cached.requestedAt)) {
          client = cached.client;
          readyPin = awaited.success;
        }
      }
    }

    const isLive = endpoints.kind === "Live";
    if (readyPin === undefined) {
      setSigningIn(true);
      const pin = await runResult(client.createPin({ strong: isLive }));
      setSigningIn(false);
      if (Result.isFailure(pin)) {
        setScreen({ kind: "Connect", error: describe(pin.failure) });
        return;
      }
      readyPin = pin.success;
    }

    let authUrl: string | undefined;
    let popup: Window | null = null;
    if (isLive) {
      authUrl = Auth.oauthUrl(client.ctx, readyPin);
      popup = openPlexAuthPopup(authUrl);
      if (popup === null) {
        Storage.savePendingAuth({ id: readyPin.id, code: readyPin.code });
        window.location.assign(Auth.oauthUrl(client.ctx, readyPin, window.location.href));
        return;
      }
    }

    const abort = new AbortController();
    setLinkAbort(abort);
    setScreen({ kind: "Linking", client, pin: readyPin, authUrl });
    const token = await runCancellable(
      client.waitForToken(readyPin.id, isLive ? { code: readyPin.code } : undefined),
      abort.signal,
    );
    setLinkAbort(null);
    if (popup && !popup.closed) popup.close();
    if (token === undefined) return;
    if (Result.isFailure(token)) setScreen({ kind: "Connect", error: describe(token.failure) });
    else await finish(client, token.success);
  }

  /** Plex or SyncPlay answered a room change: say so if it failed, and read the rooms again. */
  function roomChanged(result: Result.Result<void, { readonly message: string }>) {
    if (Result.isFailure(result)) setNotice(describe(result.failure));
    setRoomsRevision((n) => n + 1);
  }

  /**
   * End what the stage held that outlives a re-render. A closed room player keeps its seat, shown
   * as buffering because nothing plays here now; Leave Room gives the seat up (a host's room ends).
   */
  function teardown(previous: Stage, next: Stage, session: Session, client: WebClient) {
    if (previous.kind !== "Together") return;
    if (next.kind === "Together" && next.joined.room.id === previous.joined.room.id) return;
    const { joined } = previous;
    if (roomLinks.exit(joined) === "Kept") {
      if (joined.sync.isOpen()) void runResult(joined.sync.setReady(false)).then(roomChanged);
      else setRoomsRevision((n) => n + 1);
      return;
    }
    const isHost = hostId(joined.room) === session.user.id;
    void runResult(
      isHost
        ? client.rooms.remove(session, joined.room.id)
        : client.rooms.leave(session, joined.room.id),
    ).then(roomChanged);
  }

  function signOut() {
    dropPending();
    const current = stageRef.current;
    if (current.kind === "Together") current.joined.sync.close();
    roomLinks.drop();
    Storage.forget();
    write(Route.home, "replace");
    routed.current = false;
    known.current.clear();
    setStage(idle);
    setModal(closed);
    setView(home);
    setNotice(null);
    setScreen({ kind: "Connect", error: null });
  }

  /** Another Plex Home profile's token: sign in again as that profile, on its own servers. */
  function switchProfile(client: WebClient, token: string) {
    dropPending();
    const current = stageRef.current;
    if (current.kind === "Together") current.joined.sync.close();
    roomLinks.drop();
    Storage.saveServer(null);
    Storage.clearCachedCatalog();
    write(Route.home, "replace");
    known.current.clear();
    setStage(idle);
    setModal(closed);
    setView(home);
    setNotice(null);
    void finish(client, token);
  }

  if (screen.kind === "Connect") {
    const wanted = currentRoute();
    const emulatorParam = new URLSearchParams(window.location.search).get("emulator");
    return (
      <Connect
        error={screen.error}
        busy={signingIn}
        pendingRoom={wanted?.kind === "Room" ? wanted.roomId : undefined}
        emulatorOrigin={emulatorParam !== null ? emulatorParam || defaultEmulator : undefined}
        onLive={() => link(Endpoints.live())}
        onEmulator={(o) => link(Endpoints.emulator(o))}
      />
    );
  }

  if (screen.kind === "Loading") return <LoadingShell label={screen.label} />;

  if (screen.kind === "Linking") {
    const { client, pin, authUrl } = screen;
    const endpoints = client.ctx.endpoints;
    return (
      <main
        data-screen="linking"
        className="bg-background flex min-h-svh flex-col items-center justify-center p-6 md:p-10"
      >
        <section className="frost shadow-glass flex w-full max-w-sm flex-col items-center gap-6 rounded-2xl border bg-(--glass-card) p-6 text-center sm:p-8">
          <div className="bg-primary/10 text-primary flex size-12 items-center justify-center rounded-xl">
            <Command className="size-6" />
          </div>
          {endpoints.kind === "Live" && authUrl !== undefined ? (
            <>
              <div className="flex flex-col items-center gap-2">
                <h1 className="text-xl font-bold tracking-tight">Finish signing in on Plex</h1>
                <Spinner label="Waiting for Plex sign-in" />
              </div>
              <div className="flex w-full flex-col gap-2">
                <Button
                  type="button"
                  size="lg"
                  className="w-full"
                  onClick={() => {
                    const reopened = openPlexAuthPopup(authUrl);
                    if (reopened === null) {
                      Storage.savePendingAuth({ id: pin.id, code: pin.code });
                      window.location.assign(Auth.oauthUrl(client.ctx, pin, window.location.href));
                    }
                  }}
                >
                  Open Plex sign-in
                </Button>
                <Button
                  type="button"
                  variant="ghost"
                  className="w-full"
                  onClick={() => {
                    linkAbort?.abort();
                    Storage.savePendingAuth(null);
                    setNotice(null);
                    setScreen({ kind: "Connect", error: null });
                  }}
                >
                  Cancel
                </Button>
              </div>
            </>
          ) : (
            <>
              <div className="flex flex-col items-center gap-2">
                <h1 className="text-xl font-bold tracking-tight">Link this browser</h1>
                <button
                  type="button"
                  aria-label={`Copy PIN ${pin.code.split("").join(" ")}`}
                  onClick={() => void navigator.clipboard?.writeText(pin.code)}
                  className="bg-muted hover:bg-accent relative cursor-pointer rounded-xl border px-9 py-3 font-mono text-3xl leading-none font-bold tracking-[0.25em] transition-colors"
                >
                  {/* Tracking also pads the last digit; pull it back so the PIN sits centered. */}
                  <span className="web-pin -mr-[0.25em]">{pin.code}</span>
                  <Copy
                    aria-hidden="true"
                    className="text-muted-foreground absolute top-1/2 right-3 size-3.5 -translate-y-1/2"
                  />
                </button>
              </div>
              {notice ? (
                <p className="text-destructive text-sm" role="alert">
                  {notice}
                </p>
              ) : null}
              <div className="flex w-full flex-col gap-2">
                {endpoints.kind === "Emulator" ? (
                  <Button
                    type="button"
                    size="lg"
                    className="w-full"
                    onClick={async () => {
                      const result = await runResult(
                        Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id),
                      );
                      if (Result.isFailure(result)) setNotice(describe(result.failure));
                    }}
                  >
                    Approve PIN
                  </Button>
                ) : null}
                <Button
                  type="button"
                  variant="ghost"
                  className="w-full"
                  onClick={() => {
                    linkAbort?.abort();
                    setNotice(null);
                    setScreen({ kind: "Connect", error: null });
                  }}
                >
                  Cancel
                </Button>
              </div>
            </>
          )}
        </section>
      </main>
    );
  }

  const { ready: current } = screen;
  const { client, session, catalog, servers } = current;

  /** Move to a view and stage together, ending whatever the old stage held open. */
  function settle(nextView: View, next: Stage) {
    teardown(stageRef.current, next, session, client);
    // One room at a time: opening another closes the kept link, but its room stays on Home.
    if (next.kind === "Together") roomLinks.drop();
    stageRef.current = next;
    setView(nextView);
    setStage(next);
    setModal(closed);
    setStatus(null);
  }

  /** In-app navigation: one Back step per page. */
  function go(
    nextView: View,
    next: Stage,
    mode: "push" | "replace" = "push",
    /** State that must change in the same render as the page, such as the server it is on. */
    alongside: () => void = () => {},
  ) {
    const update = () => {
      alongside();
      settle(nextView, next);
    };
    navSeq.current += 1;
    const transitionable =
      stage.kind !== "Playing" &&
      stage.kind !== "Together" &&
      next.kind !== "Playing" &&
      next.kind !== "Together";
    if (transitionable) {
      runViewTransition(update);
    } else {
      update();
    }
    write(routeOf(nextView, next), mode);
  }

  /** Close the top page: step Back when this tab came from one, else land on the view. */
  function back(fallback: View = view) {
    if (Route.depth(window.history.state) > 0) window.history.back();
    else go(fallback, idle, "replace");
  }

  const lookup = (ratingKey: string) =>
    known.current.get(ratingKey) ??
    [...catalog.continueWatching, ...catalog.libraries.flatMap((l) => l.items)].find(
      (i) => i.ratingKey === ratingKey,
    );

  function remember(item: MediaItem) {
    known.current.set(item.ratingKey, item);
  }

  /** An item for an address: from what this tab has seen, else from the server. */
  async function resolveItem(ratingKey: string) {
    const seen = lookup(ratingKey);
    if (seen) return Result.succeed(seen);
    setStatus("Opening");
    const result = await runResult(client.details(catalog.server, ratingKey));
    if (Result.isSuccess(result)) remember(result.success);
    return result;
  }

  /**
   * Resolves to why the item could not start, if it could not. `leaving` runs only once it can,
   * right before the page changes.
   */
  async function playItem(item: MediaItem, mode: "push" | "replace", leaving = () => {}) {
    remember(item);
    const seq = ++navSeq.current;
    setStatus(`Starting ${item.title}`);
    const result = await runResult(prepare(client, catalog.server, item));
    if (seq !== navSeq.current) return undefined;
    setStatus(null);
    if (Result.isFailure(result)) return describe(result.failure);
    leaving();
    go(view, { kind: "Playing", planned: result.success }, mode);
    return undefined;
  }

  async function play(item: MediaItem) {
    const failure = await playItem(item, "push");
    if (failure !== undefined) setNotice(failure);
  }

  async function tune(channel: Channel) {
    const seq = ++navSeq.current;
    // A tuner can take over ten seconds to deliver.
    setStatus(`Tuning ${channel.title}`);
    preloadEngine("channel");
    const result = await runResult(
      client
        .liveStream(catalog.server, channel)
        .pipe(Effect.flatMap((stream) => prepareLive(client, catalog.server, channel, stream))),
    );
    if (seq !== navSeq.current) {
      // Something else was opened meanwhile, so nobody is left to watch this.
      const tuned = Result.isSuccess(result) ? result.success.live?.tuned : undefined;
      if (tuned !== undefined) release(client, catalog.server, tuned);
      return;
    }
    setStatus(null);
    if (Result.isFailure(result)) setNotice(describe(result.failure));
    else go(view, { kind: "Playing", planned: result.success });
  }

  /** Open an item known only by key, such as an episode's show. */
  async function openItem(ratingKey: string) {
    const seq = ++navSeq.current;
    const result = await resolveItem(ratingKey);
    if (seq !== navSeq.current) return;
    setStatus(null);
    if (Result.isFailure(result)) return setNotice(describe(result.failure));
    openDetails(result.success);
  }

  function openDetails(item: MediaItem) {
    remember(item);
    go(view, { kind: "Details", item });
  }

  /**
   * A watchlist title opens as the server's own item: one this tab has seen, else a search of the
   * server by title matched on the Discover id. Titles the server does not have say so.
   */
  async function openWatchlisted(entry: WatchlistEntry) {
    const { server } = catalog;
    const seen = Watchlist.match(entry, [
      ...known.current.values(),
      ...catalog.continueWatching,
      ...catalog.libraries.flatMap((l) => l.items),
    ]);
    if (seen) return openDetails(seen);
    const seq = ++navSeq.current;
    setStatus(`Looking for ${entry.title} on ${server.name}`);
    const result = await runResult(client.search(server, entry.title));
    if (seq !== navSeq.current) return;
    setStatus(null);
    if (Result.isFailure(result))
      return setNotice(
        `Could not look for ${entry.title} on ${server.name}: ${describe(result.failure)} It is still on your watchlist.`,
      );
    const found = Watchlist.match(
      entry,
      result.success.flatMap((group) => group.items),
    );
    if (found) return openDetails(found);
    setNotice(
      `${entry.title} is on your Plex watchlist, but ${server.name} does not have it. Add it to a library in Plex to watch it here.`,
    );
  }

  /**
   * Add or remove an item on the Plex watchlist. The shelf and toggle change at once; a refused
   * change puts back only this title, and says so, while the same account is signed in (Watchlist
   * is account-wide across servers).
   */
  async function setOnWatchlist(item: MediaItem, on: boolean) {
    const key = Watchlist.keyOf(item);
    if (key === undefined || watchlist.kind !== "Known") return false;
    const token = session.token;
    const before = watchlist.entries;
    watchlistEdits.current += 1;
    setWatchlist({ kind: "Known", entries: Watchlist.toggled(before, item, key, on) });
    const result = await runResult(
      on ? client.addToWatchlist(session, key) : client.removeFromWatchlist(session, key),
    );
    if (Result.isSuccess(result)) return true;
    if (readyRef.current?.session.token !== token) return false;
    setWatchlist((now) =>
      now.kind === "Known"
        ? { kind: "Known", entries: Watchlist.reverted(now.entries, before, key) }
        : now,
    );
    setNotice(
      `${describe(result.failure)} ${item.title} is ${on ? "still not" : "still"} on your Plex watchlist.`,
    );
    return false;
  }

  /** Change the Continue Watching row, only while the same account and server are shown. */
  function updateContinueWatching(
    owner: Owner,
    update: (row: readonly MediaItem[]) => readonly MediaItem[],
  ) {
    setScreen((now) =>
      now.kind === "Ready" && owns(now.ready, owner)
        ? {
            ...now,
            ready: {
              ...now.ready,
              catalog: {
                ...now.ready.catalog,
                continueWatching: update(now.ready.catalog.continueWatching),
              },
            },
          }
        : now,
    );
  }

  /**
   * Hide an item from Continue Watching. The row drops it at once; a refused removal puts only
   * this item back where it was, and says so.
   */
  async function removeFromContinueWatching(item: MediaItem) {
    const owner = ownerOf(current);
    const index = catalog.continueWatching.findIndex((i) => i.ratingKey === item.ratingKey);
    removedKeys.current.add(item.ratingKey);
    updateContinueWatching(owner, (row) => row.filter((i) => i.ratingKey !== item.ratingKey));
    const result = await runResult(
      client.removeFromContinueWatching(catalog.server, item.ratingKey),
    );
    if (Result.isSuccess(result)) return true;
    removedKeys.current.delete(item.ratingKey);
    if (!owns(readyRef.current, owner)) return false;
    if (index !== -1) updateContinueWatching(owner, (row) => reinsert(row, item, index));
    setNotice(
      `${describe(result.failure)} ${item.title} was not removed from Continue Watching; its progress is unchanged.`,
    );
    return false;
  }

  /** Open a top-level destination from the header, palette or a shelf, at the top of the page. */
  function open(next: View) {
    go(next, idle);
    window.scrollTo({ top: 0 });
  }

  const openLibrary = (media: MediaKind | null) => open({ kind: "Library", media });

  function navigate(destination: Destination) {
    if (destination === "Home") open(home);
    else if (destination === "Library") openLibrary(null);
    else open({ kind: "Rooms" });
  }

  async function enterRoom(
    room: RoomData,
    item: MediaItem,
    server: VerifiedServer,
    mode: "push" | "replace",
    seq: number,
  ) {
    const kept = roomLinks.resume(room.id);
    if (kept) {
      go(view, { kind: "Together", joined: { ...kept, room, item, server } }, mode);
      return true;
    }
    const probe: PositionProbe = { current: () => undefined };
    const sync = await runResult(
      client.syncplay(session, room, { localPositionMs: () => probe.current() }),
    );
    if (seq !== navSeq.current) {
      if (Result.isSuccess(sync)) sync.success.close();
      return false;
    }
    if (Result.isFailure(sync)) {
      setStatus(null);
      setNotice(describe(sync.failure));
      return false;
    }
    go(view, { kind: "Together", joined: { room, sync: sync.success, item, probe, server } }, mode);
    return true;
  }

  /** Open a room this account is in; any failure says why and leaves the page as it was. */
  async function openRoom(id: string, mode: "push" | "replace", seq = ++navSeq.current) {
    setStatus("Opening Watch Together room");
    const fail = (message: string) => {
      if (seq !== navSeq.current) return false;
      setStatus(null);
      setNotice(message);
      return false;
    };
    const room = await runResult(client.rooms.join(session, id));
    if (Result.isFailure(room)) return fail(describe(room.failure));
    const source = room.success.sourceUri
      ? Together.parseSourceUri(room.success.sourceUri)
      : undefined;
    const isSource = (s: VerifiedServer) => s.machineIdentifier === source?.machineIdentifier;
    // Not connected (yet): it may be one that is still answering.
    const server = servers.find(isSource) ?? (await everyServer.current).find(isSource);
    if (!source || !server)
      return fail(
        "This Watch Together room plays from a server this browser is not connected to. Ask the host which server it is on.",
      );
    const item = await runResult(client.item(server, source.key));
    if (Result.isFailure(item)) return fail(describe(item.failure));
    if (seq !== navSeq.current) return false;
    return enterRoom(room.success, item.success, server, mode, seq);
  }

  /**
   * Draw what an address names. Back/Forward pass `none` (the browser already moved); the boot
   * pass uses `replace` so the address ends up canonical. Anything that cannot be opened falls
   * back to the view with a notice, never to a broken page.
   */
  onRoute.current = (route, mode) => {
    const seq = ++navSeq.current;
    // Pages draw over the current view; Home, a library or an unknown address replace it.
    const backdrop =
      route === undefined ||
      !(route.kind === "Item" || route.kind === "Watch" || route.kind === "Room")
        ? viewOf(route)
        : view;
    const fallBack = (message: string) => {
      if (seq !== navSeq.current) return;
      setNotice(message);
      settle(backdrop, idle);
      write(routeOf(backdrop, idle), "replace");
    };
    if (route === undefined) return fallBack("That address has no page here, so you are on Home.");
    if (mode === "replace") write(route, "replace");
    switch (route.kind) {
      case "Home":
      case "Library":
      case "Section":
      case "Hub":
      case "Collection":
      case "Watchlist":
      case "Rooms":
      case "Settings":
        return settle(backdrop, idle);
      case "Item":
        return void resolveItem(route.ratingKey).then((result) => {
          if (seq !== navSeq.current) return;
          if (Result.isFailure(result)) return fallBack(describe(result.failure));
          settle(backdrop, { kind: "Details", item: result.success });
        });
      case "Watch":
        return void resolveItem(route.ratingKey).then(async (result) => {
          if (seq !== navSeq.current) return;
          if (Result.isFailure(result)) return fallBack(describe(result.failure));
          setStatus(`Starting ${result.success.title}`);
          const planned = await runResult(prepare(client, catalog.server, result.success));
          if (seq !== navSeq.current) return;
          if (Result.isFailure(planned)) return fallBack(describe(planned.failure));
          settle(backdrop, { kind: "Playing", planned: planned.success });
        });
      case "Room":
        if (
          stageRef.current.kind === "Together" &&
          stageRef.current.joined.room.id === route.roomId
        )
          return;
        return void openRoom(route.roomId, "replace", seq).then((opened) => {
          if (!opened && seq === navSeq.current) write(routeOf(view, stageRef.current), "replace");
        });
    }
  };

  /** Re-read progress-bearing rows (Continue Watching, shelves) after playback or marking. */
  async function refresh() {
    setProgressRevision((n) => n + 1);
    const id = ++refreshes.current.started;
    const owner = ownerOf(current);
    const { server } = catalog;
    const result = await runResult(
      Effect.all(
        [
          client.libraries(server),
          client.continueWatching(server),
          Effect.result(client.homeHubs(server)),
        ],
        { concurrency: 3 },
      ),
    );
    if (!owns(readyRef.current, owner) || id < refreshes.current.shown) return;
    if (Result.isFailure(result))
      return setNotice(
        `Could not refresh ${server.name}: ${describe(result.failure)} What you see may be out of date.`,
      );
    refreshes.current.shown = id;
    const [libraries, continueWatching, hubs] = result.success;
    setScreen((now) =>
      now.kind === "Ready" && owns(now.ready, owner)
        ? {
            kind: "Ready",
            ready: {
              ...now.ready,
              catalog: {
                ...now.ready.catalog,
                libraries,
                continueWatching,
                hubs: Result.getOrElse(hubs, () => now.ready.catalog.hubs),
              },
            },
            freshness: now.freshness,
          }
        : now,
    );
  }

  async function switchServer(
    machineIdentifier: string,
    nextView: View = home,
    next: Stage = idle,
  ) {
    const server = servers.find((s) => s.machineIdentifier === machineIdentifier);
    if (!server || server.machineIdentifier === catalog.server.machineIdentifier) return;
    const token = session.token;
    const seq = ++navSeq.current;
    const pinEdit = pinEdits.current;
    const label = `Opening ${server.name}`;
    setStatus(label);
    const result = await runResult(
      loadCatalog(client, server, loadAccount(client, session), catalog.pinned),
    );
    if (readyRef.current?.session.token !== token) return;
    setStatus((now) => (now === label ? null : now));
    // Opening anything else meanwhile, such as a library on a third server, wins.
    if (seq !== navSeq.current) return;
    if (Result.isFailure(result))
      return setNotice(
        `Could not open ${server.name}: ${describe(result.failure)} You are still browsing ${catalog.server.name}.`,
      );
    Storage.saveServer(server.machineIdentifier);
    known.current.clear();
    setNotice(result.success.notice);
    // The page and its server change together: a section key means nothing on the old server.
    if (next.kind === "Details") remember(next.item);
    const opened = next.kind !== "None" || nextView.kind === "Collection";
    go(nextView, next, opened ? "push" : "replace", () =>
      setScreen((now) =>
        now.kind === "Ready" && now.ready.session.token === token
          ? {
              kind: "Ready",
              ready: {
                ...now.ready,
                catalog:
                  pinEdits.current === pinEdit
                    ? result.success.catalog
                    : { ...result.success.catalog, pinned: now.ready.catalog.pinned },
              },
              freshness: "Live",
            }
          : now,
      ),
    );
  }

  /** Open a library on any server, switching to that server first when it is another one. */
  function openServerSection(machineIdentifier: string, sectionKey: string) {
    const next: View = { kind: "Section", sectionKey };
    if (machineIdentifier === catalog.server.machineIdentifier) open(next);
    else void switchServer(machineIdentifier, next);
  }

  /** Open a search result, on whichever server has it. */
  function openFound({ server, item }: Found) {
    const page = Palette.collectionPage(item);
    if (server.machineIdentifier === catalog.server.machineIdentifier)
      return page === undefined ? openDetails(item) : open(page);
    setModal(closed);
    if (page === undefined)
      void switchServer(server.machineIdentifier, home, { kind: "Details", item });
    else void switchServer(server.machineIdentifier, page);
  }

  /** Swap in a pin list. Pins are account-wide, so they apply whichever server is shown. */
  function setPinned(token: string, pinned: readonly PinnedSource[]) {
    pinEdits.current += 1;
    setScreen((now) =>
      now.kind === "Ready" && now.ready.session.token === token
        ? { ...now, ready: { ...now.ready, catalog: { ...now.ready.catalog, pinned } } }
        : now,
    );
  }

  /**
   * Pin or unpin a library on any server in the account's synced Plex sidebar. The sidebar
   * changes at once; a failed sync puts the pins back and says so.
   */
  async function togglePin(source: PinnedSource, action: PinAction) {
    if (pinSaving.kind === "Saving") return;
    const { token } = session;
    const before = catalog.pinned;
    setPinned(token, SidebarPins.apply(before, source, action));
    setPinSaving({ kind: "Saving", source });
    const result = await runResult(client.togglePinnedSource(session, source, action));
    setPinSaving({ kind: "Idle" });
    if (Result.isSuccess(result)) return setPinned(token, result.success);
    if (readyRef.current?.session.token !== token) return;
    setPinned(token, before);
    setNotice(
      `${describe(result.failure)} ${source.title || `Library ${source.directoryID}`} is shown ${action === "pin" ? "unpinned" : "pinned"} again here; reload to see what Plex has saved.`,
    );
  }

  async function startRoom(item: MediaItem, users: readonly number[]) {
    const room = await runResult(
      client.rooms.create(session, {
        title: item.title,
        sourceUri: Together.sourceUri(catalog.server.machineIdentifier, item.key),
        ...(users.length > 0 ? { users } : {}),
      }),
    );
    if (Result.isFailure(room)) return setNotice(describe(room.failure));
    const seq = ++navSeq.current;
    await enterRoom(room.success, item, catalog.server, "push", seq);
  }

  const themeAction = (theme: ThemeMode, label: string): PaletteAction => ({
    id: `theme-${theme}`,
    label,
    icon: theme,
    keywords: ["mode", "theme", "appearance"],
    current: appearance.theme === theme,
    run: () => {
      appearance.setTheme(theme);
      setModal(closed);
    },
  });
  const actions: readonly PaletteAction[] = [
    {
      id: "home",
      label: "Go to Home",
      icon: "home",
      keywords: ["navigation"],
      run: () => open(home),
    },
    {
      id: "watchlist",
      label: "Open Watchlist",
      icon: "watchlist",
      keywords: ["navigation", "saved", "later"],
      run: () => open({ kind: "Watchlist" }),
    },
    {
      id: "appearance",
      label: "Appearance settings",
      icon: "settings",
      keywords: ["preferences", "colors", "themes", "account", "profile", "server"],
      run: () => open({ kind: "Settings" }),
    },
    themeAction("light", "Use light mode"),
    themeAction("dark", "Use dark mode"),
    themeAction("system", "Use system theme"),
  ];

  const closeModal = () => setModal(closed);

  const groups = ServerGroups.of({
    session,
    servers,
    catalog,
    sections: serverLibraries.sections,
  });
  const libraryPicker = {
    groups,
    pins: ServerGroups.pins(groups, catalog.pinned),
    pinning: pinSaving.kind === "Saving" ? pinSaving.source : null,
    onOpenServerSection: openServerSection,
    onOpenLiveTv: () => openLibrary("liveTv"),
    onTogglePin: (source: PinnedSource, isPinned: boolean) =>
      void togglePin(source, isPinned ? "unpin" : "pin"),
    onRetryServer: serverLibraries.retry,
  };
  const activeLibraryTab =
    stage.kind !== "Details" &&
    stage.kind !== "Together" &&
    (view.kind === "Library" || view.kind === "Section")
      ? LibraryTabs.select(LibraryTabs.of(catalog), view)
      : undefined;
  const activeLibraryTitle = activeLibraryTab ? LibraryTabs.label(activeLibraryTab) : undefined;
  const activeSectionKey =
    activeLibraryTab?.kind === "Section" ? activeLibraryTab.library.section.key : undefined;

  const saved = Storage.library(catalog.server.machineIdentifier);
  const lastLibrary = saved !== undefined && LibraryTabs.has(catalog, saved) ? saved : undefined;
  const currentRouteVal: Route =
    stage.kind === "Details"
      ? { kind: "Item", ratingKey: stage.item.ratingKey }
      : stage.kind === "Playing"
        ? { kind: "Watch", ratingKey: stage.planned.item.ratingKey }
        : stage.kind === "Together"
          ? { kind: "Room", roomId: stage.joined.room.id }
          : view;

  /** Up from an item: its library, then its show and season. */
  function itemCrumbs(row: MediaItem): readonly AppHeaderBreadcrumb[] {
    const item = detailed?.ratingKey === row.ratingKey ? detailed : row;
    const library = catalog.libraries.find(
      (l) =>
        l.section.key === String(item.librarySectionID) ||
        l.items.some((i) => i.ratingKey === item.ratingKey),
    );
    return [
      ...(library === undefined
        ? []
        : [
            {
              label: LibraryTabs.title(library),
              href: Route.format({ kind: "Section", sectionKey: library.section.key }),
              onClick: () => open({ kind: "Section", sectionKey: library.section.key }),
            },
          ]),
      ...[
        { ratingKey: item.grandparentRatingKey, label: item.grandparentTitle },
        { ratingKey: item.parentRatingKey, label: item.parentTitle },
      ].flatMap(({ ratingKey, label }) =>
        ratingKey === undefined || label === undefined
          ? []
          : [
              {
                label,
                href: Route.format({ kind: "Item", ratingKey }),
                onClick: () => void openItem(ratingKey),
              },
            ],
      ),
      { label: item.title },
    ];
  }

  const breadcrumbs = ((): readonly AppHeaderBreadcrumb[] => {
    if (stage.kind === "Details") return itemCrumbs(stage.item);
    if (stage.kind === "Together") return [{ label: "Watch Together" }];
    switch (view.kind) {
      case "Library":
      case "Section":
        return [{ label: activeLibraryTitle ?? "Library" }];
      case "Hub":
      case "Collection":
        return [{ label: view.title }];
      case "Watchlist":
        return [{ label: "Watchlist" }];
      case "Rooms":
        return [{ label: "Watch Together" }];
      case "Settings":
        return [{ label: "Settings" }, { label: "Appearance" }];
      case "Home":
        return [];
    }
  })();

  /** Resolves to why Plex refused the switch, if it did. */
  async function switchToProfile(user: HomeUser, pin?: string) {
    const result = await runResult(client.home.switchUser(session, user, pin));
    if (Result.isFailure(result)) return describe(result.failure);
    switchProfile(client, result.success);
    return undefined;
  }

  async function setWatched(item: MediaItem, watched: boolean) {
    const result = await runResult(
      watched
        ? client.scrobble(catalog.server, item.ratingKey)
        : client.unscrobble(catalog.server, item.ratingKey),
    );
    if (Result.isFailure(result)) {
      setNotice(describe(result.failure));
      return;
    }
    refresh();
  }

  latestActions.current = {
    onSelect: openDetails,
    onSelectWatchlist: (entry) => void openWatchlisted(entry),
    onPlay: play,
    onWatchTogether: (item) => setModal({ kind: "Invite", item }),
    onOpenHub: ({ key, title }) => {
      if (key !== undefined) open({ kind: "Hub", key, title });
    },
    onOpenWatchlist: () => open({ kind: "Watchlist" }),
    onOpenRoom: (id) => void openRoom(id, "push"),
    onRemoveFromContinueWatching: (item) => void removeFromContinueWatching(item),
    onSetWatched: (item, watched) => void setWatched(item, watched),
    onToggleWatchlist: (item, on) => void setOnWatchlist(item, on),
    onAddToPlaylist: (item) => setModal({ kind: "Playlist", item }),
    onGetInfo: (item) => setModal({ kind: "Info", item }),
  };

  return (
    <ServerImages client={client} server={catalog.server}>
      <PosterActionsProvider value={posterActions}>
        <OfflineBanner />
        <div className="web-shell h-svh max-w-screen overflow-hidden overscroll-none">
          <SidebarProvider className="h-full min-h-0 overflow-hidden">
            <AppSidebar
              session={session}
              server={catalog.server}
              current={currentRouteVal}
              {...libraryPicker}
              onNavigate={navigate}
              onSettings={() => open({ kind: "Settings" })}
              onSignOut={signOut}
            />

            <SidebarInset className="h-svh w-0 max-w-full min-w-0 flex-1 overflow-x-hidden overflow-y-auto overscroll-none md:h-[calc(100svh-1rem)]">
              <AppHeader
                breadcrumbs={breadcrumbs}
                center={
                  activeSectionKey !== undefined &&
                  (view.kind === "Library" || view.kind === "Section") ? (
                    <LibraryPivotTabs
                      active={LibraryTabs.pivot(view)}
                      onSelect={(pivot) =>
                        go({ kind: "Section", sectionKey: activeSectionKey, pivot }, idle)
                      }
                    />
                  ) : undefined
                }
                mobile={
                  activeLibraryTitle ? (
                    <LibraryHeaderDropdown
                      libraryTitle={activeLibraryTitle}
                      server={catalog.server}
                      current={currentRouteVal}
                      {...libraryPicker}
                    />
                  ) : undefined
                }
                trailing={status ? <Spinner label={status} /> : undefined}
                onSearch={() => setModal({ kind: "Palette" })}
                onHome={() => navigate("Home")}
              />

              {notice ? (
                <div
                  className="border-destructive/30 bg-destructive/10 mx-4 mt-4 flex items-center justify-between gap-3 rounded-xl border px-4 py-3 text-sm md:mx-8"
                  role="alert"
                >
                  <span>{notice}</span>
                  <Button type="button" variant="ghost" size="sm" onClick={() => setNotice(null)}>
                    Dismiss
                  </Button>
                </div>
              ) : null}

              {stage.kind === "Together" ? (
                <ServerImages client={client} server={stage.joined.server}>
                  <TogetherSession
                    key={stage.joined.room.id}
                    client={client}
                    server={stage.joined.server}
                    session={session}
                    room={stage.joined.room}
                    sync={stage.joined.sync}
                    item={stage.joined.item}
                    probe={stage.joined.probe}
                    onClose={() => back()}
                    onLeave={() => {
                      roomLinks.leave(stage.joined.room.id);
                      back();
                    }}
                    onProgressSaved={refresh}
                  />
                </ServerImages>
              ) : stage.kind === "Details" ? (
                <Details
                  key={stage.item.ratingKey}
                  client={client}
                  catalog={catalog}
                  item={stage.item}
                  watchlist={watchlist}
                  onSelect={openDetails}
                  onPlay={play}
                  onWatchTogether={(item) => setModal({ kind: "Invite", item })}
                  onChanged={refresh}
                  onLoaded={setDetailed}
                  onSetWatchlist={setOnWatchlist}
                  onRemoveFromContinueWatching={removeFromContinueWatching}
                />
              ) : view.kind === "Settings" ? (
                <SettingsView
                  session={session}
                  server={catalog.server}
                  servers={servers}
                  homeUsers={homeUsers}
                  onSwitchServer={(id) => void switchServer(id)}
                  onSwitchProfile={switchToProfile}
                />
              ) : view.kind === "Library" || view.kind === "Section" ? (
                <LibraryView
                  client={client}
                  catalog={catalog}
                  route={view}
                  onRoute={(route, mode) => go(route, idle, mode)}
                  onSelect={openDetails}
                  onPlay={play}
                  onWatchTogether={(item) => setModal({ kind: "Invite", item })}
                  onTune={tune}
                />
              ) : view.kind === "Hub" ? (
                <GridPage>
                  <PagedGrid
                    listKey={`${catalog.server.machineIdentifier}:${view.key}`}
                    load={(options) => client.hubPage(catalog.server, view.key, options)}
                    label={view.title}
                    shape="poster"
                    emptyMessage={`${view.title} is empty.`}
                    onSelect={openDetails}
                    onPlay={play}
                    onWatchTogether={(item) => setModal({ kind: "Invite", item })}
                  />
                </GridPage>
              ) : view.kind === "Collection" ? (
                <GridPage>
                  <ListView
                    key={`${catalog.server.machineIdentifier}:${view.ratingKey}`}
                    client={client}
                    server={catalog.server}
                    list={{ kind: "Collection", collection: view }}
                    shape="poster"
                    backLabel="Back"
                    onBack={() => back(home)}
                    onDeleted={() => {}}
                    onSelect={openDetails}
                    onPlay={play}
                    onWatchTogether={(item) => setModal({ kind: "Invite", item })}
                  />
                </GridPage>
              ) : view.kind === "Watchlist" ? (
                <GridPage>
                  <WatchlistGrid
                    watchlist={watchlist}
                    onSelect={(entry) => void openWatchlisted(entry)}
                  />
                </GridPage>
              ) : view.kind === "Rooms" ? (
                <Rooms
                  client={client}
                  session={session}
                  revision={roomsRevision}
                  onOpen={(id) => void openRoom(id, "push")}
                />
              ) : (
                <HomeWithRooms
                  client={client}
                  session={session}
                  revision={roomsRevision}
                  catalog={catalog}
                  watchlist={watchlist}
                  onOpenRoom={pageActions.onOpenRoom}
                  onSelect={pageActions.onSelect}
                  onSelectWatchlist={pageActions.onSelectWatchlist}
                  onPlay={pageActions.onPlay}
                  onWatchTogether={pageActions.onWatchTogether}
                  onRemoveFromContinueWatching={pageActions.onRemoveFromContinueWatching}
                  onOpenHub={pageActions.onOpenHub}
                  onOpenWatchlist={pageActions.onOpenWatchlist}
                />
              )}
            </SidebarInset>

            <MobileNav
              session={session}
              server={catalog.server}
              servers={servers}
              current={currentRouteVal}
              {...libraryPicker}
              lastLibrary={lastLibrary}
              homeUsers={homeUsers}
              onSwitchProfile={switchToProfile}
              onNavigate={navigate}
              onSearch={() => setModal({ kind: "Palette" })}
              onSettings={() => open({ kind: "Settings" })}
              onSwitchServer={(id) => void switchServer(id)}
              onSignOut={signOut}
            />
          </SidebarProvider>

          <Dialog
            open={modal.kind === "Invite"}
            onOpenChange={(isOpen) => {
              if (!isOpen) closeModal();
            }}
          >
            <DialogPopup className="max-w-lg">
              {modal.kind === "Invite" ? (
                <>
                  <DialogHeader>
                    <DialogTitle>Watch Together</DialogTitle>
                    <DialogDescription>
                      Choose who can join the synchronized session for {modal.item.title}.
                    </DialogDescription>
                  </DialogHeader>
                  <Invite
                    key={modal.item.ratingKey}
                    client={client}
                    session={session}
                    item={modal.item}
                    onStart={(users) => startRoom(modal.item, users)}
                    onCancel={closeModal}
                  />
                </>
              ) : null}
            </DialogPopup>
          </Dialog>

          <MediaInfoDialog
            client={client}
            server={catalog.server}
            item={modal.kind === "Info" ? modal.item : null}
            open={modal.kind === "Info"}
            onOpenChange={(isOpen) => {
              if (!isOpen) closeModal();
            }}
          />

          <AddToPlaylistDialog
            client={client}
            server={catalog.server}
            item={modal.kind === "Playlist" ? modal.item : null}
            open={modal.kind === "Playlist"}
            onOpenChange={(isOpen) => {
              if (!isOpen) closeModal();
            }}
          />

          {stage.kind === "Playing" ? (
            <SoloPlayer
              key={stage.planned.item.ratingKey}
              client={client}
              server={catalog.server}
              planned={stage.planned}
              onClose={() => back()}
              onPlayNext={(item, leaving) => playItem(item, "replace", leaving)}
              onProgressSaved={refresh}
            />
          ) : null}
          {modal.kind === "Palette" ? (
            <CommandPalette
              client={client}
              servers={servers}
              actions={actions}
              onSelect={openFound}
              onClose={closeModal}
            />
          ) : null}
          {modal.kind === "Shortcuts" ? <ShortcutsDialog onClose={closeModal} /> : null}
        </div>
      </PosterActionsProvider>
    </ServerImages>
  );
}

/** Memoized, so a dialog or notice over Home does not redraw it. */
const HomeWithRooms = memo(function HomeWithRooms({
  client,
  session,
  revision,
  ...props
}: Omit<HomeProps, "rooms"> & {
  readonly client: WebClient;
  readonly session: Session;
  /** Changes when the rooms should be read again. */
  readonly revision: number;
}) {
  const [rooms, setRooms] = useState<readonly RoomData[]>([]);
  useEffect(
    () =>
      watchRooms(client, session, (result) => {
        if (Result.isSuccess(result)) setRooms(result.success);
      }),
    [client, session, revision],
  );
  return <Home {...props} rooms={rooms} />;
});

/** How often a room list on screen is read again. */
const roomRefreshMs = 10_000;

/**
 * Read the account's rooms now and then again while the tab is showing: friends open and close them,
 * and Plex sends nothing to say so. `onResult` hears about changes and failures only. Returns the
 * way to stop.
 */
function watchRooms(
  client: WebClient,
  session: Session,
  onResult: (result: Result.Result<readonly RoomData[], { readonly message: string }>) => void,
): () => void {
  let stopped = false;
  let shown: string | undefined;
  const read = () =>
    void runResult(client.rooms.list(session)).then((result) => {
      if (stopped) return;
      // The same rooms again are not news: the page around them would redraw for nothing.
      const rooms = Result.isSuccess(result) ? JSON.stringify(result.success) : undefined;
      if (rooms !== undefined && rooms === shown) return;
      shown = rooms;
      onResult(result);
    });
  const readIfShowing = () => {
    if (document.visibilityState === "visible") read();
  };
  read();
  const timer = window.setInterval(readIfShowing, roomRefreshMs);
  document.addEventListener("visibilitychange", readIfShowing);
  return () => {
    stopped = true;
    window.clearInterval(timer);
    document.removeEventListener("visibilitychange", readIfShowing);
  };
}
/** The Plex Home's profiles, or none outside a Home. */
function useHomeUsers(client: WebClient | undefined, session: Session | undefined) {
  const [users, setUsers] = useState<readonly HomeUser[]>([]);
  const token = session?.token;
  useEffect(() => {
    setUsers([]);
    if (client === undefined || session === undefined) return;
    let cancelled = false;
    void runResult(client.home.users(session)).then((result) => {
      if (!cancelled && Result.isSuccess(result) && result.success.kind === "Home")
        setUsers(result.success.users);
    });
    return () => {
      cancelled = true;
    };
    // The live session replaces the restored one with the same token.
  }, [client, token]);
  return users;
}

function GridPage({ children }: { readonly children: ReactNode }) {
  return (
    <main className="flex min-w-0 flex-1 flex-col px-4 py-4 pb-24 md:px-8 md:pb-10">
      {children}
    </main>
  );
}

function WatchlistGrid(props: {
  readonly watchlist: WatchlistState;
  readonly onSelect: (entry: WatchlistEntry) => void;
}) {
  const { watchlist } = props;
  if (watchlist.kind === "Unknown")
    return <GridSkelly name="multiplex-watchlist" shape="poster" label="Loading your watchlist" />;
  if (watchlist.entries.length === 0)
    return (
      <p className="text-muted-foreground text-sm">
        Your Plex watchlist is empty. Add movies and shows to it from their menu.
      </p>
    );
  return (
    <ul className={gridClass} aria-label="Watchlist items">
      {watchlist.entries.map((entry) => (
        <li key={entry.ratingKey}>
          <WatchlistTile entry={entry} onSelect={props.onSelect} />
        </li>
      ))}
    </ul>
  );
}

export function Connect(props: {
  readonly error: string | null;
  readonly busy?: boolean | undefined;
  readonly pendingRoom: string | undefined;
  readonly emulatorOrigin?: string | undefined;
  readonly onLive: () => void;
  readonly onEmulator: (origin: string) => void;
}) {
  const [invalid, setInvalid] = useState<string | null>(null);
  function handleEmulator(origin: string) {
    if (!URL.canParse(origin)) {
      setInvalid(`"${origin}" is not a URL. Use the form ${defaultEmulator}.`);
      return;
    }
    setInvalid(null);
    props.onEmulator(origin);
  }
  const errorText = invalid ?? props.error ?? undefined;
  return (
    <div className="relative">
      {props.pendingRoom ? (
        <div
          role="status"
          className="fixed inset-x-0 top-4 z-10 mx-auto w-fit rounded-full border bg-card/90 px-4 py-1.5 text-xs shadow-sm backdrop-blur-sm"
        >
          Sign in to open Watch Together room <code>{props.pendingRoom}</code>.
        </div>
      ) : null}
      <LoginForm
        defaultEmulatorOrigin={props.emulatorOrigin || defaultEmulator}
        showEmulator={props.emulatorOrigin !== undefined}
        error={errorText}
        signingIn={props.busy === true}
        onPlexSignIn={props.onLive}
        onEmulatorConnect={handleEmulator}
      />
    </div>
  );
}

const members = (count: number) => (count === 1 ? "1 member" : `${count} members`);

function Rooms(props: {
  readonly client: WebClient;
  readonly session: Session;
  /** Changes when the rooms should be read again. */
  readonly revision: number;
  readonly onOpen: (id: string) => void;
}) {
  const { client, session, revision } = props;
  const [rooms, setRooms] = useState<RoomList>({ kind: "Loading" });
  useEffect(
    () =>
      watchRooms(client, session, (result) =>
        setRooms((shown) =>
          Result.isSuccess(result)
            ? { kind: "Loaded", rooms: result.success }
            : // A refresh that fails keeps the list on screen; the next one tries again.
              shown.kind === "Loaded"
              ? shown
              : { kind: "Failed", message: describe(result.failure) },
        ),
      ),
    [client, session, revision],
  );
  return <RoomsView rooms={rooms} onOpen={props.onOpen} />;
}

type RoomList =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
  | { readonly kind: "Loaded"; readonly rooms: readonly RoomData[] };

export function RoomsView(props: {
  readonly rooms: RoomList;
  readonly onOpen: (id: string) => void;
}) {
  const { rooms } = props;
  return (
    <main className="mx-auto flex w-full max-w-4xl flex-1 flex-col gap-6 px-4 py-6 pb-24 md:px-8">
      <header className="flex flex-col gap-1">
        <h1 className="text-2xl font-semibold tracking-tight">Watch Together</h1>
        <p className="text-muted-foreground text-sm">Rooms you host or are invited to on Plex.</p>
      </header>
      {rooms.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          {rooms.message}
        </p>
      ) : rooms.kind === "Loading" ? (
        <ListSkelly name="multiplex-rooms" count={3} label="Loading Watch Together rooms" />
      ) : rooms.rooms.length === 0 ? (
        <div className="bg-card/60 flex flex-col items-center gap-3 rounded-2xl border p-10 text-center">
          <div className="bg-muted flex size-12 items-center justify-center rounded-full">
            <Users className="text-muted-foreground size-6" />
          </div>
          <p className="text-sm font-medium">No active rooms</p>
          <p className="text-muted-foreground max-w-sm text-xs">
            No rooms you are invited to. Start one from any movie or episode.
          </p>
        </div>
      ) : (
        <ul className="flex flex-col gap-3">
          {rooms.rooms.map((room) => (
            <li
              key={room.id}
              className="bg-card/70 flex items-center justify-between gap-4 rounded-xl border p-4"
            >
              <div className="flex min-w-0 flex-col gap-1">
                <span className="truncate font-medium">{room.title}</span>
                <div className="flex items-center gap-2">
                  <Badge variant="secondary">{members(room.users.length)}</Badge>
                </div>
              </div>
              <Button type="button" variant="secondary" onClick={() => props.onOpen(room.id)}>
                <Play className="size-3.5 fill-current" />
                Open
              </Button>
            </li>
          ))}
        </ul>
      )}
    </main>
  );
}
