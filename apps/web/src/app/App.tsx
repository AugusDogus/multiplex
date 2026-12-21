import { Effect, Result } from "effect";
import { type FormEvent, useCallback, useEffect, useRef, useState } from "react";
import { Auth, type Pin, type Session } from "../client/auth";
import { ClientIdentity, Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import { createWebClient, type WebClient } from "../client/index";
import { type Channel, MediaKind, type MediaItem } from "../client/library";
import type { SyncPlaySession } from "../client/syncplay/session";
import { type Room as RoomData, Together } from "../client/together";
import { MultiplexLimits, MultiplexLogo, PlayerIcon, Sheet } from "../components/ui";
import { CatalogCache, type Ready } from "./catalogCache";
import { Details } from "./Details";
import { type Catalog, Home, HomeSkeleton } from "./Home";
import { LibraryView } from "./LibraryView";
import { CommandPalette, Keys, paletteKeys, ShortcutsDialog } from "./CommandPalette";
import type { PaletteAction } from "./palette";
import { Invite, Profiles } from "./People";
import { Route } from "./router";
import { describe, runCancellable, runResult } from "./run";
import { CatalogScope, type SavedSession, Storage } from "./storage";
import { type Planned, type PositionProbe, prepare, SoloPlayer, TogetherSession } from "./Watch";

type Screen =
  | { readonly kind: "Connect"; readonly error: string | null }
  | { readonly kind: "Linking"; readonly client: WebClient; readonly pin: Pin }
  /** Signed out and waiting on plex.tv (a PIN request): a plain status, no app shell. */
  | { readonly kind: "Pending"; readonly label: string }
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

/** The page under any sheet: Home or one library section. */
type View = { readonly kind: "Home" } | { readonly kind: "Library"; readonly sectionKey: string };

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
  | { readonly kind: "Rooms" }
  | { readonly kind: "Settings" };

/** Why a sign-in could not be loaded; only `Rejected` means the token itself is no good. */
type LoadFailure = { readonly kind: "Rejected" | "Unavailable"; readonly message: string };

const defaultEmulator = "http://127.0.0.1:32401";
const home: View = { kind: "Home" };
const idle: Stage = { kind: "None" };
const closed: Modal = { kind: "None" };

function makeClient(endpoints: Endpoints) {
  return createWebClient({ endpoints, identity: ClientIdentity.make(Storage.clientIdentifier()) });
}

const endpointsOf = (saved: SavedSession) =>
  saved.mode === "Live" ? Endpoints.live() : Endpoints.emulator(saved.origin);

/** Libraries are required; Live TV and Continue Watching are optional on a server. */
function loadCatalog(client: WebClient, server: VerifiedServer) {
  return Effect.all(
    [
      client.libraries(server),
      Effect.result(client.channels(server)),
      Effect.result(client.continueWatching(server)),
    ],
    { concurrency: 3 },
  ).pipe(
    Effect.map(([libraries, channels, resume]) => {
      const catalog: Catalog = {
        server,
        libraries,
        channels: Result.getOrElse(channels, () => []),
        continueWatching: Result.getOrElse(resume, () => []),
      };
      // Say what is missing instead of failing the whole sign-in.
      const notices = [
        ...(Result.isFailure(channels)
          ? [`Live TV guide unavailable: ${describe(channels.failure)}`]
          : []),
        ...(Result.isFailure(resume)
          ? [`Continue Watching unavailable: ${describe(resume.failure)}`]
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
  return client.signIn(token).pipe(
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
    Effect.flatMap((session) =>
      Effect.gen(function* () {
        const servers = yield* client.servers(session);
        const saved = Storage.server();
        const server = servers.find((s) => s.machineIdentifier === saved) ?? servers[0];
        const { catalog, notice } = yield* loadCatalog(client, server);
        const ready: Ready = { client, session, servers, catalog };
        return { ready, notice };
      }).pipe(Effect.mapError(unavailable)),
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
  const snapshot = Storage.cachedCatalog(CatalogScope.of(saved));
  if (snapshot === undefined)
    return { kind: "Loading", label: "Signing in and finding your server…" };
  const ready = CatalogCache.restore(makeClient(endpointsOf(saved)), saved, snapshot);
  return { kind: "Ready", ready, freshness: "Cached" };
}

const currentRoute = () => Route.parse(window.location.href);

/** The view a route is drawn over: its own library, else Home. */
const viewOf = (route: Route | undefined): View =>
  route?.kind === "Library" ? { kind: "Library", sectionKey: route.sectionKey } : home;

function routeOf(view: View, stage: Stage): Route {
  switch (stage.kind) {
    case "Details":
      return { kind: "Item", ratingKey: stage.item.ratingKey };
    case "Playing":
      return { kind: "Watch", ratingKey: stage.planned.item.ratingKey };
    case "Together":
      return { kind: "Room", roomId: stage.joined.room.id };
    case "None":
      return view.kind === "Home" ? Route.home : { kind: "Library", sectionKey: view.sectionKey };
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
  const [stage, setStage] = useState<Stage>(idle);
  const [modal, setModal] = useState<Modal>(closed);
  const [status, setStatus] = useState<string | null>(null);
  const [notice, setNotice] = useState<string | null>(() =>
    currentRoute() === undefined
      ? `Nothing lives at ${window.location.pathname}, so you are on Home instead.`
      : null,
  );
  const [linkAbort, setLinkAbort] = useState<AbortController | null>(null);
  /** Latest stage for teardown during navigation, and a counter that drops stale resolutions. */
  const stageRef = useRef(stage);
  stageRef.current = stage;
  const navSeq = useRef(0);
  /** Items seen this session by rating key, so Back/Forward reopen them without a fetch. */
  const known = useRef(new Map<string, MediaItem>());
  /** Applies an address to the Ready app; set during render so it always sees the latest state. */
  const onRoute = useRef<(route: Route | undefined, mode: "replace" | "none") => void>(() => {});
  const routed = useRef(false);
  const booted = useRef(false);
  onRoute.current = () => {};

  // An unknown address falls back to Home instead of rendering a page that does not exist.
  useEffect(() => {
    if (currentRoute() === undefined) write(Route.home, "replace");
  }, []);

  useEffect(() => {
    const listener = () => onRoute.current(currentRoute(), "none");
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

  // Every catalog Plex confirms becomes the next reload's first frame.
  useEffect(() => {
    if (screen.kind === "Ready" && screen.freshness === "Live") CatalogCache.save(screen.ready);
  }, [screen]);

  const finish = useCallback(async (client: WebClient, token: string) => {
    setScreen({ kind: "Loading", label: "Signing in and finding your server…" });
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
    setScreen({ kind: "Ready", ready: result.success.ready, freshness: "Live" });
  }, []);

  /** Behind a cached first frame: load the live catalog silently and swap it in. */
  const revalidate = useCallback(async (client: WebClient, token: string) => {
    const result = await runResult(load(client, token));
    if (Result.isSuccess(result)) {
      setNotice(result.success.notice);
      setScreen((current) =>
        current.kind === "Ready"
          ? { kind: "Ready", ready: result.success.ready, freshness: "Live" }
          : current,
      );
      return;
    }
    if (result.failure.kind === "Rejected") {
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

  useEffect(() => {
    const saved = Storage.session();
    if (!saved || booted.current) return;
    booted.current = true;
    const client = screen.kind === "Ready" ? screen.ready.client : makeClient(endpointsOf(saved));
    if (screen.kind === "Ready") void revalidate(client, saved.token);
    else void finish(client, saved.token);
    // Boot only: later screens never re-read the saved session.
  }, []);

  // A section the live catalog does not have (removed, or another server's) falls back to Home.
  const missingLibrary =
    screen.kind === "Ready" &&
    screen.freshness === "Live" &&
    view.kind === "Library" &&
    !screen.ready.catalog.libraries.some((l) => l.section.key === view.sectionKey);
  useEffect(() => {
    if (!missingLibrary) return;
    setNotice("That library is not on this server, so you are on Home.");
    setView(home);
    if (stageRef.current.kind === "None") write(Route.home, "replace");
  }, [missingLibrary]);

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
    const client = makeClient(endpoints);
    setScreen({ kind: "Pending", label: "Requesting a PIN from Plex…" });
    const pin = await runResult(client.createPin());
    if (Result.isFailure(pin)) {
      setScreen({ kind: "Connect", error: describe(pin.failure) });
      return;
    }
    const abort = new AbortController();
    setLinkAbort(abort);
    setScreen({ kind: "Linking", client, pin: pin.success });
    const token = await runCancellable(client.waitForToken(pin.success.id), abort.signal);
    setLinkAbort(null);
    if (token === undefined) return;
    if (Result.isFailure(token)) setScreen({ kind: "Connect", error: describe(token.failure) });
    else await finish(client, token.success);
  }

  /** Leave whatever the stage held that outlives a re-render: a room's socket and seat. */
  function teardown(previous: Stage, next: Stage, session: Session, client: WebClient) {
    if (previous.kind !== "Together") return;
    if (next.kind === "Together" && next.joined.room.id === previous.joined.room.id) return;
    const { joined } = previous;
    joined.sync.close();
    const isHost = joined.room.users[0]?.id === session.user.id;
    void runResult(
      isHost
        ? client.rooms.remove(session, joined.room.id)
        : client.rooms.leave(session, joined.room.id),
    ).then((result) => {
      if (Result.isFailure(result)) setNotice(describe(result.failure));
    });
  }

  function signOut() {
    const current = stageRef.current;
    if (current.kind === "Together") current.joined.sync.close();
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
    const current = stageRef.current;
    if (current.kind === "Together") current.joined.sync.close();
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
    return (
      <Connect
        error={screen.error}
        pendingRoom={wanted?.kind === "Room" ? wanted.roomId : undefined}
        onLive={() => link(Endpoints.live())}
        onEmulator={(o) => link(Endpoints.emulator(o))}
      />
    );
  }

  if (screen.kind === "Pending")
    return (
      <main className="web-center">
        <p className="web-muted" role="status">
          {screen.label}
        </p>
      </main>
    );

  if (screen.kind === "Loading")
    return (
      <div className="web-shell">
        <header className="web-header">
          <span className="web-brand">
            <MultiplexLogo />
            Multiplex
          </span>
        </header>
        <HomeSkeleton label={screen.label} />
      </div>
    );

  if (screen.kind === "Linking") {
    const { client, pin } = screen;
    const endpoints = client.ctx.endpoints;
    return (
      <main className="web-center">
        <section className="web-card">
          <p className="web-overline">Link this browser</p>
          <p className="web-pin" aria-label={`PIN ${pin.code.split("").join(" ")}`}>
            {pin.code}
          </p>
          {endpoints.kind === "Live" ? (
            <p className="web-muted">
              Go to{" "}
              <a href={endpoints.linkUrl} target="_blank" rel="noreferrer">
                plex.tv/link
              </a>{" "}
              and enter this code. This page continues on its own.
            </p>
          ) : (
            <>
              <p className="web-muted">
                Local emulator: approve the PIN to stand in for plex.tv/link.
              </p>
              <button
                type="button"
                className="mpx-button"
                data-variant="primary"
                onClick={async () => {
                  const result = await runResult(
                    Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id),
                  );
                  if (Result.isFailure(result)) setNotice(describe(result.failure));
                }}
              >
                Approve PIN
              </button>
            </>
          )}
          {notice ? (
            <p className="web-notice" role="alert">
              {notice}
            </p>
          ) : null}
          <button
            type="button"
            className="mpx-button"
            data-variant="ghost"
            onClick={() => {
              linkAbort?.abort();
              setScreen({ kind: "Connect", error: null });
            }}
          >
            Cancel
          </button>
        </section>
      </main>
    );
  }

  const { ready: current } = screen;
  const { client, session, catalog, servers } = current;

  /** Move to a view and stage together, ending whatever the old stage held open. */
  function settle(nextView: View, next: Stage) {
    teardown(stageRef.current, next, session, client);
    stageRef.current = next;
    setView(nextView);
    setStage(next);
    setModal(closed);
    setStatus(null);
  }

  /** In-app navigation: one Back step per page. */
  function go(nextView: View, next: Stage, mode: "push" | "replace" = "push") {
    navSeq.current += 1;
    settle(nextView, next);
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
    setStatus("Opening…");
    const result = await runResult(client.details(catalog.server, ratingKey));
    if (Result.isSuccess(result)) remember(result.success);
    return result;
  }

  async function playItem(item: MediaItem, mode: "push" | "replace") {
    remember(item);
    const seq = ++navSeq.current;
    setStatus(`Starting ${item.title}…`);
    const result = await runResult(prepare(client, catalog.server, item));
    if (seq !== navSeq.current) return;
    setStatus(null);
    if (Result.isFailure(result)) return setNotice(describe(result.failure));
    go(view, { kind: "Playing", planned: result.success }, mode);
  }

  const play = (item: MediaItem) => playItem(item, "push");

  async function tune(channel: Channel) {
    const seq = ++navSeq.current;
    const result = await runResult(
      client
        .liveStream(catalog.server, channel)
        .pipe(Effect.flatMap((item) => prepare(client, catalog.server, item))),
    );
    if (seq !== navSeq.current) return;
    if (Result.isFailure(result)) setNotice(describe(result.failure));
    else go(view, { kind: "Playing", planned: result.success });
  }

  function openDetails(item: MediaItem) {
    remember(item);
    go(view, { kind: "Details", item });
  }

  function openLibrary(sectionKey: string) {
    go({ kind: "Library", sectionKey }, idle);
    window.scrollTo({ top: 0 });
  }

  async function enterRoom(
    room: RoomData,
    item: MediaItem,
    server: VerifiedServer,
    mode: "push" | "replace",
    seq: number,
  ) {
    const probe: PositionProbe = { current: () => undefined };
    const sync = await runResult(
      client.syncplay(session, room, {
        chatMax: MultiplexLimits.chatMaxMessages,
        localPositionMs: () => probe.current(),
      }),
    );
    if (Result.isFailure(sync)) {
      setNotice(describe(sync.failure));
      return false;
    }
    if (seq !== navSeq.current) {
      sync.success.close();
      return false;
    }
    go(view, { kind: "Together", joined: { room, sync: sync.success, item, probe, server } }, mode);
    return true;
  }

  /** Join by ID; any failure says why and leaves the page as it was. */
  async function joinRoom(id: string, mode: "push" | "replace", seq = ++navSeq.current) {
    setStatus(`Joining room ${id}…`);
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
    const server = source
      ? servers.find((s) => s.machineIdentifier === source.machineIdentifier)
      : undefined;
    if (!source || !server)
      return fail(
        `Room ${id} plays from a server this browser is not connected to. Ask the host which server it is on.`,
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
      route === undefined || route.kind === "Home" || route.kind === "Library"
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
          setStatus(`Starting ${result.success.title}…`);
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
        return void joinRoom(route.roomId, "replace", seq).then((joined) => {
          if (!joined && seq === navSeq.current) write(routeOf(view, stageRef.current), "replace");
        });
    }
  };

  /** Re-read progress-bearing rows (Continue Watching, shelves) after playback or marking. */
  async function refresh() {
    const { server } = catalog;
    const result = await runResult(
      Effect.all([client.libraries(server), client.continueWatching(server)], { concurrency: 2 }),
    );
    if (Result.isFailure(result))
      return setNotice(
        `Could not refresh ${server.name}: ${describe(result.failure)} What you see may be out of date.`,
      );
    const [libraries, continueWatching] = result.success;
    setScreen((now) =>
      now.kind === "Ready" &&
      now.ready.catalog.server.machineIdentifier === server.machineIdentifier
        ? {
            kind: "Ready",
            ready: { ...now.ready, catalog: { ...now.ready.catalog, libraries, continueWatching } },
            freshness: now.freshness,
          }
        : now,
    );
  }

  async function switchServer(machineIdentifier: string) {
    const server = servers.find((s) => s.machineIdentifier === machineIdentifier);
    if (!server || server.machineIdentifier === catalog.server.machineIdentifier) return;
    setStatus(`Opening ${server.name}…`);
    const result = await runResult(loadCatalog(client, server));
    setStatus(null);
    if (Result.isFailure(result))
      return setNotice(
        `Could not open ${server.name}: ${describe(result.failure)} You are still browsing ${catalog.server.name}.`,
      );
    Storage.saveServer(server.machineIdentifier);
    known.current.clear();
    setNotice(result.success.notice);
    go(home, idle, "replace");
    setScreen({
      kind: "Ready",
      ready: { ...current, catalog: result.success.catalog },
      freshness: "Live",
    });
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

  const library =
    view.kind === "Library"
      ? catalog.libraries.find((l) => l.section.key === view.sectionKey)
      : undefined;

  const actions: readonly PaletteAction[] = [
    { id: "home", label: "Home", group: "Go to", icon: "home", run: () => go(home, idle) },
    ...catalog.libraries
      .filter((l) => l.kind !== "liveTv")
      .map((l): PaletteAction => ({
        id: `library-${l.section.key}`,
        label: l.section.title || MediaKind.label(l.kind),
        group: "Go to",
        icon: "library",
        keywords: ["library", MediaKind.label(l.kind)],
        run: () => openLibrary(l.section.key),
      })),
    {
      id: "rooms",
      label: "Watch Together rooms",
      group: "Go to",
      icon: "users",
      keywords: ["open", "join", "party"],
      run: () => setModal({ kind: "Rooms" }),
    },
    ...servers
      .filter((s) => s.machineIdentifier !== catalog.server.machineIdentifier)
      .map((s): PaletteAction => ({
        id: `server-${s.machineIdentifier}`,
        label: `Switch server to ${s.name}`,
        group: "Actions",
        icon: "server",
        run: () => {
          setModal(closed);
          void switchServer(s.machineIdentifier);
        },
      })),
    {
      id: "profile",
      label: "Switch profile",
      group: "Actions",
      icon: "user",
      keywords: ["plex", "home", "user", "account"],
      run: () => setModal({ kind: "Settings" }),
    },
    {
      id: "settings",
      label: "Settings",
      group: "Actions",
      icon: "settings",
      keywords: ["account", "theme", "appearance", "dark", "light", "sign", "out", "server"],
      run: () => setModal({ kind: "Settings" }),
    },
    {
      id: "shortcuts",
      label: "Keyboard shortcuts",
      group: "Actions",
      icon: "keyboard",
      keywords: ["keys", "help", "hotkeys"],
      keys: ["?"],
      run: () => setModal({ kind: "Shortcuts" }),
    },
  ];

  const closeModal = () => setModal(closed);

  return (
    <div className="web-shell">
      <header className="web-header">
        <button type="button" className="web-brand" onClick={() => go(home, idle)}>
          <MultiplexLogo />
          Multiplex
        </button>
        {servers.length > 1 ? (
          <ServerSwitcher servers={servers} current={catalog.server} onSwitch={switchServer} />
        ) : (
          <span className="web-muted">{catalog.server.name}</span>
        )}
        {status ? (
          <span className="web-muted" role="status">
            {status}
          </span>
        ) : null}
        <span className="web-spacer" />
        <button
          type="button"
          className="web-search-trigger"
          aria-label="Search or jump to"
          aria-keyshortcuts="Meta+K Control+K /"
          onClick={() => setModal({ kind: "Palette" })}
        >
          <PlayerIcon name="search" small />
          <span className="web-search-trigger__label">Search</span>
          <Keys keys={paletteKeys} />
        </button>
        <button
          type="button"
          className="mpx-button"
          data-variant="secondary"
          onClick={() => setModal({ kind: "Rooms" })}
        >
          Rooms
        </button>
        <button
          type="button"
          className="mpx-button"
          data-variant="ghost"
          onClick={() => setModal({ kind: "Settings" })}
        >
          {session.user.title}
        </button>
      </header>
      {notice ? (
        <p className="web-notice web-notice--page" role="alert">
          {notice}{" "}
          <button
            type="button"
            className="mpx-button"
            data-variant="ghost"
            onClick={() => setNotice(null)}
          >
            Dismiss
          </button>
        </p>
      ) : null}
      {view.kind === "Library" && library ? (
        <LibraryView
          key={`${catalog.server.machineIdentifier}-${library.section.key}`}
          client={client}
          catalog={catalog}
          library={library}
          onSelect={openDetails}
          onBack={() => back(home)}
        />
      ) : view.kind === "Library" ? (
        <HomeSkeleton label="Opening library…" />
      ) : (
        <Home
          catalog={catalog}
          onSelect={openDetails}
          onPlay={play}
          onWatchTogether={(item) => setModal({ kind: "Invite", item })}
          onTune={tune}
          onSeeAll={(l) => openLibrary(l.section.key)}
        />
      )}
      <Sheet
        open={stage.kind === "Details"}
        title={stage.kind === "Details" ? stage.item.title : ""}
        placement="bottom"
        onClose={() => back()}
      >
        {stage.kind === "Details" ? (
          <Details
            key={stage.item.ratingKey}
            client={client}
            catalog={catalog}
            item={stage.item}
            onSelect={openDetails}
            onPlay={play}
            onWatchTogether={(item) => setModal({ kind: "Invite", item })}
            onChanged={refresh}
          />
        ) : null}
      </Sheet>
      <Sheet
        open={modal.kind === "Invite"}
        title={modal.kind === "Invite" ? `Watch Together · ${modal.item.title}` : ""}
        placement="bottom"
        onClose={closeModal}
      >
        {modal.kind === "Invite" ? (
          <Invite
            key={modal.item.ratingKey}
            client={client}
            session={session}
            item={modal.item}
            onStart={(users) => startRoom(modal.item, users)}
          />
        ) : null}
      </Sheet>
      <Sheet
        open={modal.kind === "Rooms"}
        title="Watch Together rooms"
        placement="side"
        onClose={closeModal}
      >
        {modal.kind === "Rooms" ? (
          <Rooms
            client={client}
            session={session}
            onJoin={(id) => {
              closeModal();
              void joinRoom(id, "push");
            }}
          />
        ) : null}
      </Sheet>
      <Sheet
        open={modal.kind === "Settings"}
        title="Settings"
        placement="side"
        onClose={closeModal}
      >
        {modal.kind === "Settings" ? (
          <Settings
            ready={current}
            onSwitch={switchServer}
            onSwitchProfile={(token) => switchProfile(client, token)}
            onSignOut={signOut}
          />
        ) : null}
      </Sheet>
      {stage.kind === "Playing" ? (
        <SoloPlayer
          key={stage.planned.item.ratingKey}
          client={client}
          server={catalog.server}
          planned={stage.planned}
          onClose={() => back()}
          onPlayNext={(item) => playItem(item, "replace")}
          onProgressSaved={refresh}
        />
      ) : null}
      {stage.kind === "Together" ? (
        <TogetherSession
          key={stage.joined.room.id}
          client={client}
          server={stage.joined.server}
          session={session}
          room={stage.joined.room}
          sync={stage.joined.sync}
          item={stage.joined.item}
          probe={stage.joined.probe}
          onLeave={() => back()}
          onProgressSaved={refresh}
        />
      ) : null}
      {modal.kind === "Palette" ? (
        <CommandPalette
          client={client}
          catalog={catalog}
          actions={actions}
          onSelectItem={openDetails}
          onClose={closeModal}
        />
      ) : null}
      {modal.kind === "Shortcuts" ? <ShortcutsDialog onClose={closeModal} /> : null}
    </div>
  );
}

function Connect(props: {
  readonly error: string | null;
  readonly pendingRoom: string | undefined;
  readonly onLive: () => void;
  readonly onEmulator: (origin: string) => void;
}) {
  const [origin, setOrigin] = useState(defaultEmulator);
  const [invalid, setInvalid] = useState<string | null>(null);
  function submit(event: FormEvent) {
    event.preventDefault();
    if (!URL.canParse(origin))
      return setInvalid(`"${origin}" is not a URL. Use the form ${defaultEmulator}.`);
    setInvalid(null);
    props.onEmulator(origin);
  }
  return (
    <main className="web-center">
      <section className="web-card">
        <MultiplexLogo className="web-hero-logo" label="Multiplex" />
        <h1 className="web-title">Watch together, straight from Plex.</h1>
        <p className="web-muted">
          This browser talks to plex.tv, your media server and Watch Together directly. No Multiplex
          account or backend is involved.
        </p>
        {props.error ? (
          <p className="web-notice" role="alert">
            {props.error}
          </p>
        ) : null}
        {props.pendingRoom ? (
          <p className="web-notice" role="status">
            Sign in to join Watch Together room <code>{props.pendingRoom}</code>. It opens as soon
            as you are in.
          </p>
        ) : null}
        <button type="button" className="mpx-button" data-variant="primary" onClick={props.onLive}>
          Sign in with Plex
        </button>
      </section>
      <form className="web-card" onSubmit={submit}>
        <p className="web-overline">Developer</p>
        <h2 className="web-subtitle">Connect to Local Emulator</h2>
        <p className="web-muted">
          Run <code>bun run emulate</code>, then connect. Same code paths, synthetic data.
        </p>
        <label className="web-field">
          <span>Emulator origin</span>
          <input
            className="mpx-input"
            value={origin}
            onChange={(e) => setOrigin(e.target.value)}
            inputMode="url"
          />
        </label>
        {invalid ? (
          <p className="web-notice" role="alert">
            {invalid}
          </p>
        ) : null}
        <button type="submit" className="mpx-button" data-variant="secondary">
          Connect to Local Emulator
        </button>
      </form>
    </main>
  );
}

function Rooms(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly onJoin: (id: string) => void;
}) {
  const { client, session } = props;
  const [rooms, setRooms] = useState<readonly RoomData[] | string | null>(null);
  const [id, setId] = useState("");
  useEffect(() => {
    let cancelled = false;
    runResult(client.rooms.list(session)).then((result) => {
      if (!cancelled)
        setRooms(Result.isSuccess(result) ? result.success : describe(result.failure));
    });
    return () => {
      cancelled = true;
    };
  }, [client, session]);
  return (
    <>
      <form
        className="web-row"
        onSubmit={(e) => {
          e.preventDefault();
          if (id.trim()) props.onJoin(id.trim());
        }}
      >
        <input
          className="mpx-input"
          value={id}
          onChange={(e) => setId(e.target.value)}
          placeholder="Room ID"
          aria-label="Room ID"
        />
        <button type="submit" className="mpx-button" data-variant="primary" disabled={!id.trim()}>
          Join
        </button>
      </form>
      {typeof rooms === "string" ? (
        <p className="web-notice" role="alert">
          {rooms}
        </p>
      ) : rooms === null ? (
        <p className="web-muted">Loading rooms…</p>
      ) : rooms.length === 0 ? (
        <p className="web-muted">
          No rooms you are invited to. Start one from any movie or episode.
        </p>
      ) : (
        <ul className="web-list">
          {rooms.map((room) => (
            <li key={room.id} className="web-row">
              <span>
                <strong>{room.title}</strong>
                <span className="web-muted"> · {room.users.length} invited</span>
              </span>
              <button
                type="button"
                className="mpx-button"
                data-variant="secondary"
                onClick={() => props.onJoin(room.id)}
              >
                Join
              </button>
            </li>
          ))}
        </ul>
      )}
    </>
  );
}

type Theme = "system" | "light" | "dark";

/** Header pill for picking which verified server to browse. */
function ServerSwitcher(props: {
  readonly servers: readonly VerifiedServer[];
  readonly current: VerifiedServer;
  readonly onSwitch: (machineIdentifier: string) => void;
}) {
  return (
    <label className="web-server-pill">
      <span className="mpx-visually-hidden">Server</span>
      <select
        value={props.current.machineIdentifier}
        onChange={(e) => props.onSwitch(e.target.value)}
      >
        {props.servers.map((server) => (
          <option key={server.machineIdentifier} value={server.machineIdentifier}>
            {server.name}
          </option>
        ))}
      </select>
    </label>
  );
}

const connectionLabel = (server: VerifiedServer) =>
  server.local ? "local" : server.relay ? "relay" : "remote";

function Settings(props: {
  readonly ready: Ready;
  readonly onSwitch: (machineIdentifier: string) => void;
  readonly onSwitchProfile: (token: string) => void;
  readonly onSignOut: () => void;
}) {
  const { session, catalog, client, servers } = props.ready;
  const [theme, setTheme] = useState<Theme>(() => {
    const current = document.documentElement.dataset.mpxTheme;
    return current === "light" || current === "dark" ? current : "system";
  });
  function choose(next: Theme) {
    setTheme(next);
    if (next === "system") delete document.documentElement.dataset.mpxTheme;
    else document.documentElement.dataset.mpxTheme = next;
  }
  return (
    <>
      <dl className="web-facts">
        <dt>Account</dt>
        <dd>{session.user.title}</dd>
        <dt>Server</dt>
        <dd>
          {catalog.server.name} ({connectionLabel(catalog.server)})
        </dd>
        <dt>Machine ID</dt>
        <dd>
          <code>{catalog.server.machineIdentifier}</code> · verified
        </dd>
        <dt>Mode</dt>
        <dd>
          {client.ctx.endpoints.kind === "Live"
            ? "Live Plex"
            : `Local emulator (${client.ctx.endpoints.origin})`}
        </dd>
      </dl>
      <Profiles client={client} session={session} onSwitched={props.onSwitchProfile} />
      {servers.length > 1 ? (
        <fieldset className="web-field">
          <legend>Servers</legend>
          <ul className="web-list">
            {servers.map((server) => {
              const current = server.machineIdentifier === catalog.server.machineIdentifier;
              return (
                <li key={server.machineIdentifier} className="web-row">
                  <span>
                    <strong>{server.name}</strong>
                    <span className="web-muted"> · {connectionLabel(server)}</span>
                  </span>
                  <button
                    type="button"
                    className="mpx-button"
                    data-variant={current ? "primary" : "secondary"}
                    aria-pressed={current}
                    disabled={current}
                    onClick={() => props.onSwitch(server.machineIdentifier)}
                  >
                    {current ? "Browsing" : "Switch"}
                  </button>
                </li>
              );
            })}
          </ul>
        </fieldset>
      ) : null}
      <fieldset className="web-field">
        <legend>Appearance</legend>
        <div className="web-row">
          {(["system", "light", "dark"] as const).map((option) => (
            <button
              key={option}
              type="button"
              className="mpx-button"
              data-variant={theme === option ? "primary" : "secondary"}
              aria-pressed={theme === option}
              onClick={() => choose(option)}
            >
              {option[0]?.toUpperCase()}
              {option.slice(1)}
            </button>
          ))}
        </div>
      </fieldset>
      <button
        type="button"
        className="mpx-button"
        data-variant="secondary"
        onClick={props.onSignOut}
      >
        Sign out
      </button>
    </>
  );
}
