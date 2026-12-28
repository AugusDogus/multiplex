import { Effect, Result } from "effect";
import { Command, Copy } from "lucide-react";
import { type ReactNode, useEffect, useMemo, useRef, useState } from "react";
import { flushSync } from "react-dom";
import { Auth, type Session } from "../client/auth";
import { Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import { HomePinRejected } from "../client/errors";
import type { HomeUser } from "../client/home";
import type { WebClient } from "../client/index";
import { type Channel, Library, MediaKind, type MediaItem } from "../client/library";
import { type PinAction, type PinnedSource, SidebarPins } from "../client/pinnedSources";
import type { Quality } from "../client/playback";
import { type Described, Problem } from "../client/problem";
import { hostId, type Room as RoomData, Together } from "../client/together";
import { Watchlist, type WatchlistEntry } from "../client/watchlist";
import { Button } from "../components/ui/button";
import { ProblemText } from "../components/ui/problem";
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
import { ReachBanner, ReachPage } from "./Reach";
import { type ThemeMode, useTheme } from "../lib/themes/use-theme";
import { CommandPalette, ShortcutsDialog } from "./CommandPalette";
import { Details, isListed } from "./Details";
import { EmulatorSwitch } from "./emulatorSwitch";
import type { WatchlistState } from "./Home";
import { LibraryTabs, LibraryView, ListView } from "./LibraryView";
import { Spinner } from "./Loading";
import { loadAccount, loadCatalog } from "./openAccount";
import { type Found, Palette, type PaletteAction } from "./palette";
import { PageActions } from "./pageActions";
import { PagedGrid } from "./PagedGrid";
import { Invite } from "./People";
import { PosterActionsProvider } from "./posterActions";
import { release } from "./liveChannel";
import { preloadEngine } from "./preloadEngine";
import { type Destination, Route, type SettingsPage, settingsPages } from "./router";
import { runResult } from "./run";
import { RoomLinks } from "./roomLinks";
import { ServerGroups, useServerLibraries } from "./serverLibraries";
import { ServerImages } from "./serverImages";
import { Storage } from "./storage";
import { useNotice } from "./useNotice";
import { PageNotice } from "./PageNotice";
import { HiddenHeading, PageName, PageTitle } from "./PageTitle";
import { HomeWithRooms, Rooms } from "./Rooms";
import { WatchlistGrid } from "./WatchlistGrid";
import { useAccount } from "./account";
import { currentRoute, write } from "./addressBar";
import { waitingFor } from "./firstScreen";
import { closedRoom, deadLink, linkUnreachable, onHome, unknownPage } from "./linkProblems";
import { type Owner, ownerOf, owns, reinsert } from "./owner";
import { openPlexAuthPopup } from "./plexPin";
import {
  closed,
  home,
  idle,
  type Joined,
  routeOf,
  type Stage,
  type Turn,
  usePage,
  type View,
  viewOf,
} from "./page";
import { useHomeUsers } from "./useHomeUsers";
import { pageDrawn, runViewTransition } from "./viewTransition";
import { type PositionProbe, prepare, prepareLive, SoloPlayer, TogetherSession } from "./Watch";

type PinSaving =
  | { readonly kind: "Idle" }
  /** Section keys repeat across servers, so the whole pin says which library is saving. */
  | { readonly kind: "Saving"; readonly source: PinnedSource };

const unknownWatchlist: WatchlistState = { kind: "Unknown" };

const isInRoom = (stage: Stage, roomId: string) =>
  stage.kind === "Together" && stage.joined.room.id === roomId;

const typing = (event: KeyboardEvent) =>
  event.target instanceof Element &&
  event.target.closest("input, textarea, select, [contenteditable]") !== null;

export function App() {
  const page = usePage();
  const { view, stage, modal, status, setView, setModal, setStatus } = page;
  /** The open item in full, which names its library and parents for the breadcrumbs. */
  const [detailed, setDetailed] = useState<MediaItem>();
  const [pinSaving, setPinSaving] = useState<PinSaving>({ kind: "Idle" });
  const [unknownAddress] = useState(() => currentRoute() === undefined);
  const notices = useNotice(unknownAddress ? { topic: "Address", problem: unknownPage } : null);
  const { say, settle: settled } = notices;
  const account = useAccount(page, notices);
  const { screen } = account;
  const [watchlist, setWatchlist] = useState<WatchlistState>(() =>
    screen.kind === "Ready" && screen.ready.catalog.watchlist !== undefined
      ? { kind: "Known", entries: screen.ready.catalog.watchlist }
      : unknownWatchlist,
  );
  /** The room whose player was closed without leaving it, still seated over SyncPlay. */
  const [roomLinks] = useState(() => RoomLinks.make<Joined>());
  /** Bumped when this account's rooms may have changed, so room lists read them again. */
  const [roomsRevision, setRoomsRevision] = useState(0);
  const [progressRevision, setProgressRevision] = useState(0);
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
    if (screen.kind !== "Ready") routed.current = false;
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
    say(
      "Address",
      Problem.say(
        `This server has no ${MediaKind.label(missingKind)} library, so you are on its first one.`,
      ),
    );
    const fallback: View = { kind: "Library", media: null };
    setView(fallback);
    if (page.latestStage().kind === "None") write(fallback, "replace");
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
    say(
      "Address",
      Problem.say(
        "This server does not have that library, or it is empty, so you are on its first one.",
      ),
    );
    const fallback: View = { kind: "Library", media: null };
    setView(fallback);
    if (page.latestStage().kind === "None") write(fallback, "replace");
  }, [missingSection]);

  // ⌘K / Ctrl K toggles the palette anywhere; `/` opens it and `?` lists shortcuts when not typing.
  const isReady = screen.kind === "Ready";
  useEffect(() => {
    if (!isReady) return;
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
  }, [isReady]);

  /** Plex or SyncPlay answered a room change: say so if it failed, and read the rooms again. */
  function roomChanged(result: Result.Result<void, Described>) {
    if (Result.isFailure(result))
      say("Room", Problem.of(result.failure, { before: "The room did not hear that you left." }));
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
    roomLinks.drop();
    account.signOut();
  }

  if (screen.kind === "Connect") {
    const wanted = currentRoute();
    return (
      <Connect
        error={screen.error}
        busy={account.signingIn}
        pendingRoom={wanted?.kind === "Room" ? wanted.roomId : undefined}
        emulatorOrigin={EmulatorSwitch.offered(window.location.search)}
        onLive={() => account.signIn(Endpoints.live())}
        onEmulator={(o) => account.signIn(Endpoints.emulator(o))}
      />
    );
  }

  if (screen.kind === "Reaching") {
    const { client, token } = screen;
    return (
      <ReachPage
        state={screen.state}
        waiting={waitingFor(Storage.remembered())}
        {...account.reachActions(client, token)}
        onSignOut={signOut}
      />
    );
  }

  if (screen.kind === "Linking") {
    const { client, pin, authUrl } = screen;
    const endpoints = client.ctx.endpoints;
    return (
      <main
        data-screen="linking"
        className="bg-background flex min-h-svh flex-col items-center justify-center p-6 md:p-10"
      >
        <PageTitle name="Sign in" />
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
                  onClick={account.cancelSignIn}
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
              {notices.problem === null ? null : <ProblemText problem={notices.problem} />}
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
                      if (Result.isFailure(result)) say("Open", Problem.of(result.failure));
                    }}
                  >
                    Approve PIN
                  </Button>
                ) : null}
                <Button
                  type="button"
                  variant="ghost"
                  className="w-full"
                  onClick={account.cancelSignIn}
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
  const here = catalog.server.machineIdentifier;

  /** Move to a view and stage together, ending whatever the old stage held open. */
  function settle(nextView: View, next: Stage) {
    teardown(page.latestStage(), next, session, client);
    // One room at a time: opening another closes the kept link, but its room stays on Home.
    if (next.kind === "Together") roomLinks.drop();
    page.place(nextView, next);
  }

  /** In-app navigation: one Back step per page. */
  function go(
    nextView: View,
    next: Stage,
    mode: "push" | "replace" = "push",
    /** Another server that the page is on; `show` swaps it in, in the same render. */
    elsewhere?: { readonly server: string; readonly show: () => void },
  ) {
    const update = () => {
      elsewhere?.show();
      settle(nextView, next);
    };
    page.begin();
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
    write(Route.on(routeOf(nextView, next), elsewhere?.server ?? here), mode);
  }

  /** Close the top page: step Back when this tab came from one, else land on the view. */
  function back(fallback: View = view) {
    if (Route.depth(window.history.state) > 0) window.history.back();
    else go(fallback, idle, "replace");
  }

  const lookup = (ratingKey: string) =>
    page.seen.get(ratingKey) ??
    [...catalog.continueWatching, ...catalog.libraries.flatMap((l) => l.items)].find(
      (i) => i.ratingKey === ratingKey,
    );

  function remember(item: MediaItem) {
    page.seen.set(item.ratingKey, item);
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
  async function playItem(
    item: MediaItem,
    mode: "push" | "replace",
    leaving = () => {},
    quality?: Quality,
  ) {
    remember(item);
    const turn = page.begin();
    setStatus(`Starting ${item.title}`);
    const result = await runResult(prepare(client, catalog.server, item, quality));
    if (turn.isOver()) return undefined;
    setStatus(null);
    if (Result.isFailure(result))
      return Problem.of(result.failure, { before: `${item.title} could not start.` });
    settled("Play");
    leaving();
    go(view, { kind: "Playing", planned: result.success }, mode);
    return undefined;
  }

  async function play(item: MediaItem) {
    const failure = await playItem(item, "push");
    if (failure !== undefined) say("Play", failure);
  }

  async function tune(channel: Channel) {
    const turn = page.begin();
    // A tuner can take over ten seconds to deliver.
    setStatus(`Tuning ${channel.title}`);
    preloadEngine("channel");
    const result = await runResult(
      client
        .liveStream(catalog.server, channel)
        .pipe(Effect.flatMap((stream) => prepareLive(client, catalog.server, channel, stream))),
    );
    if (turn.isOver()) {
      // Something else was opened meanwhile, so nobody is left to watch this.
      const tuned = Result.isSuccess(result) ? result.success.live?.tuned : undefined;
      if (tuned !== undefined) release(client, catalog.server, tuned);
      return;
    }
    setStatus(null);
    if (Result.isFailure(result))
      return say(
        "Play",
        Problem.of(result.failure, { before: `${channel.title} could not start.` }),
      );
    settled("Play");
    go(view, { kind: "Playing", planned: result.success });
  }

  /** Open an item known only by key, such as an episode's show. */
  async function openItem(ratingKey: string) {
    const turn = page.begin();
    const result = await resolveItem(ratingKey);
    if (turn.isOver()) return;
    setStatus(null);
    if (Result.isFailure(result))
      return say("Open", Problem.of(result.failure, { before: "That page did not open." }));
    openDetails(result.success);
  }

  function openDetails(item: MediaItem) {
    remember(item);
    settled("Open");
    go(view, { kind: "Details", item });
  }

  /**
   * A watchlist title opens as the server's own item: one this tab has seen, else a search of the
   * server by title matched on the Discover id. Titles the server does not have say so.
   */
  async function openWatchlisted(entry: WatchlistEntry) {
    const { server } = catalog;
    const seen = Watchlist.match(entry, [
      ...page.seen.values(),
      ...catalog.continueWatching,
      ...catalog.libraries.flatMap((l) => l.items),
    ]);
    if (seen) return openDetails(seen);
    const turn = page.begin();
    setStatus(`Looking for ${entry.title} on ${server.name}`);
    const result = await runResult(client.search(server, entry.title));
    if (turn.isOver()) return;
    setStatus(null);
    if (Result.isFailure(result))
      return say(
        "Open",
        Problem.of(result.failure, {
          before: `Could not look for ${entry.title} on ${server.name}.`,
          after: "It is still on your watchlist.",
        }),
      );
    const found = Watchlist.match(
      entry,
      result.success.flatMap((group) => group.items),
    );
    if (found) return openDetails(found);
    say(
      "Open",
      Problem.say(
        `${entry.title} is on your Plex watchlist, but ${server.name} does not have it. Add it to a library in Plex to watch it here.`,
      ),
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
    account.edits.watchlist += 1;
    setWatchlist({ kind: "Known", entries: Watchlist.toggled(before, item, key, on) });
    const result = await runResult(
      on ? client.addToWatchlist(session, key) : client.removeFromWatchlist(session, key),
    );
    if (Result.isSuccess(result)) {
      settled("Watchlist");
      return true;
    }
    if (account.current()?.session.token !== token) return false;
    setWatchlist((now) =>
      now.kind === "Known"
        ? { kind: "Known", entries: Watchlist.reverted(now.entries, before, key) }
        : now,
    );
    say(
      "Watchlist",
      Problem.of(result.failure, {
        before: `${item.title} was not ${on ? "added to" : "removed from"} your Plex watchlist.`,
      }),
    );
    return false;
  }

  /** Change the Continue Watching row, only while the same account and server are shown. */
  function updateContinueWatching(
    owner: Owner,
    update: (row: readonly MediaItem[]) => readonly MediaItem[],
  ) {
    account.changeCatalog(
      (ready) => owns(ready, owner),
      (now) => ({ ...now, continueWatching: update(now.continueWatching) }),
    );
  }

  /**
   * Hide an item from Continue Watching. The row drops it at once; a refused removal puts only
   * this item back where it was, and says so.
   */
  async function removeFromContinueWatching(item: MediaItem) {
    const owner = ownerOf(current);
    const index = catalog.continueWatching.findIndex((i) => i.ratingKey === item.ratingKey);
    account.edits.removed.add(item.ratingKey);
    updateContinueWatching(owner, (row) => row.filter((i) => i.ratingKey !== item.ratingKey));
    const result = await runResult(
      client.removeFromContinueWatching(catalog.server, item.ratingKey),
    );
    if (Result.isSuccess(result)) {
      settled("ContinueWatching");
      return true;
    }
    account.edits.removed.delete(item.ratingKey);
    if (!owns(account.current(), owner)) return false;
    if (index !== -1) updateContinueWatching(owner, (row) => reinsert(row, item, index));
    say(
      "ContinueWatching",
      Problem.of(result.failure, {
        before: `${item.title} was not removed from Continue Watching.`,
        after: "Its progress is unchanged.",
      }),
    );
    return false;
  }

  /** Open a top-level destination from the header, palette or a shelf, at the top of the page. */
  function open(next: View) {
    go(next, idle);
    window.scrollTo({ top: 0 });
  }

  const openSettings = (to: SettingsPage) => open({ kind: "Settings", page: to });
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
    turn: Turn,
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
    if (turn.isOver()) {
      if (Result.isSuccess(sync)) sync.success.close();
      return false;
    }
    if (Result.isFailure(sync)) {
      setStatus(null);
      say("Room", closedRoom(sync.failure));
      return false;
    }
    settled("Room");
    go(view, { kind: "Together", joined: { room, sync: sync.success, item, probe, server } }, mode);
    return true;
  }

  /** Open a room this account is in; any failure says why and leaves the page as it was. */
  async function openRoom(id: string, mode: "push" | "replace", turn = page.begin()) {
    setStatus("Opening Watch Together room");
    const fail = (problem: Problem) => {
      if (turn.isOver()) return false;
      setStatus(null);
      say("Room", problem);
      return false;
    };
    const room = await runResult(client.rooms.join(session, id));
    if (Result.isFailure(room)) return fail(closedRoom(room.failure));
    const source = room.success.sourceUri
      ? Together.parseSourceUri(room.success.sourceUri)
      : undefined;
    const isSource = (s: VerifiedServer) => s.machineIdentifier === source?.machineIdentifier;
    // Not connected (yet): it may be one that is still answering.
    const server = servers.find(isSource) ?? (await account.everyServer()).find(isSource);
    if (!source || !server)
      return fail(
        Problem.say(
          "This Watch Together room plays from a server that you are not connected to. Ask the host to share the server with you.",
        ),
      );
    const item = await runResult(client.item(server, source.key));
    if (Result.isFailure(item))
      return fail(
        Problem.of(item.failure, {
          before: `The room's title could not be opened on ${server.name}.`,
        }),
      );
    if (turn.isOver()) return false;
    return enterRoom(room.success, item.success, server, mode, turn);
  }

  /**
   * Draw what an address names. Back/Forward pass `none` (the browser already moved); the boot
   * pass uses `replace` so the address ends up canonical. Anything that cannot be opened falls
   * back to the view with a notice, never to a broken page.
   */
  onRoute.current = (route, mode) => {
    const turn = page.begin();
    // Pages draw over the current view; Home, a library or an unknown address replace it.
    const backdrop =
      route === undefined ||
      !(route.kind === "Item" || route.kind === "Watch" || route.kind === "Room")
        ? viewOf(route)
        : view;
    const fallBack = (problem: Problem) => {
      if (turn.isOver()) return;
      say("Address", problem);
      settle(backdrop, idle);
      write(Route.on(routeOf(backdrop, idle), here), "replace");
    };
    if (route === undefined) return fallBack(unknownPage);
    const linked = Route.server(route);
    if (linked !== undefined && linked !== here) {
      // The other servers are not known yet. The address is read again once they are.
      if (screen.freshness === "Cached") routed.current = false;
      else void followLink(route, linked, mode, turn);
      return;
    }
    if (mode === "replace") write(Route.on(route, here), "replace");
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
          if (turn.isOver()) return;
          if (Result.isFailure(result))
            return fallBack(deadLink(result.failure, catalog.server.name, onHome));
          settle(backdrop, { kind: "Details", item: result.success });
        });
      case "Watch":
        return void resolveItem(route.ratingKey).then(async (result) => {
          if (turn.isOver()) return;
          if (Result.isFailure(result))
            return fallBack(deadLink(result.failure, catalog.server.name, onHome));
          setStatus(`Starting ${result.success.title}`);
          const planned = await runResult(prepare(client, catalog.server, result.success));
          if (turn.isOver()) return;
          if (Result.isFailure(planned))
            return fallBack(
              Problem.of(planned.failure, { before: `${result.success.title} could not start.` }),
            );
          settle(backdrop, { kind: "Playing", planned: planned.success });
        });
      case "Room":
        if (isInRoom(page.latestStage(), route.roomId)) return;
        return void openRoom(route.roomId, "replace", turn).then((opened) => {
          if (!opened && !turn.isOver())
            write(Route.on(routeOf(view, page.latestStage()), here), "replace");
        });
    }
  };

  /** A link that did not open leaves the viewer where they are, with why. */
  function stay(problem: Problem) {
    say("Address", problem);
    settle(view, idle);
    write(Route.on(routeOf(view, idle), here), "replace");
  }

  /**
   * Go where an address on another server leads: switch to that server, then draw the page. If it
   * cannot be reached, say so and stay, since the same number here is something else.
   */
  async function followLink(
    route: Route,
    machineIdentifier: string,
    mode: "replace" | "none",
    turn: Turn,
  ) {
    setStatus("Opening the server this link is on");
    const isLinked = (s: VerifiedServer) => s.machineIdentifier === machineIdentifier;
    // Not connected (yet): it may be one that is still answering.
    const server = servers.find(isLinked) ?? (await account.everyServer()).find(isLinked);
    if (turn.isOver()) return;
    if (server === undefined) return stay(linkUnreachable);
    const pinEdit = account.edits.pins;
    const [opened, item] = await Promise.all([
      runResult(loadCatalog(client, server, loadAccount(client, session), catalog.pinned)),
      route.kind === "Item" || route.kind === "Watch"
        ? runResult(client.details(server, route.ratingKey))
        : undefined,
    ]);
    if (turn.isOver() || account.current()?.session.token !== session.token) return;
    const failed = (error: { readonly message: string }) =>
      stay(deadLink(error, server.name, `You are still browsing ${catalog.server.name}.`));
    if (Result.isFailure(opened)) return failed(opened.failure);
    if (item !== undefined && Result.isFailure(item)) return failed(item.failure);
    Storage.saveServer(machineIdentifier);
    page.seen.clear();
    if (item !== undefined) remember(item.success);
    flushSync(() => {
      settle(viewOf(route), idle);
      account.openCatalog(session.token, opened.success, pinEdit);
    });
    onRoute.current(route, mode);
  }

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
    if (!owns(account.current(), owner) || id < refreshes.current.shown) return;
    if (Result.isFailure(result))
      return notices.remind(
        "Refresh",
        Problem.of(result.failure, { before: "What you see may be out of date." }),
      );
    settled("Refresh");
    refreshes.current.shown = id;
    const [libraries, continueWatching, hubs] = result.success;
    account.changeCatalog(
      (ready) => owns(ready, owner),
      (now) => ({
        ...now,
        libraries,
        continueWatching,
        hubs: Result.getOrElse(hubs, () => now.hubs),
      }),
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
    const turn = page.begin();
    const pinEdit = account.edits.pins;
    const label = `Opening ${server.name}`;
    setStatus(label);
    const result = await runResult(
      loadCatalog(client, server, loadAccount(client, session), catalog.pinned),
    );
    if (account.current()?.session.token !== token) return;
    setStatus((now) => (now === label ? null : now));
    // Opening anything else meanwhile, such as a library on a third server, wins.
    if (turn.isOver()) return;
    if (Result.isFailure(result))
      return say(
        "Server",
        Problem.of(result.failure, {
          before: `${server.name} did not open.`,
          after: `You are still browsing ${catalog.server.name}.`,
        }),
      );
    settled("Server");
    Storage.saveServer(server.machineIdentifier);
    page.seen.clear();
    // The page and its server change together: a section key means nothing on the old server.
    if (next.kind === "Details") remember(next.item);
    // Back returns to a page of the old server, whose address names it. Home names none.
    const isHome = next.kind === "None" && nextView.kind === "Home";
    go(nextView, next, isHome ? "replace" : "push", {
      server: machineIdentifier,
      show: () => account.openCatalog(token, result.success, pinEdit),
    });
  }

  /** Open a library on any server, switching to that server first when it is another one. */
  function openServerSection(machineIdentifier: string, sectionKey: string) {
    const next: View = { kind: "Section", sectionKey };
    if (machineIdentifier === catalog.server.machineIdentifier) open(next);
    else void switchServer(machineIdentifier, next);
  }

  /** Open a search result, on whichever server has it. */
  function openFound({ server, item }: Found) {
    const list = Palette.collectionPage(item);
    if (server.machineIdentifier === catalog.server.machineIdentifier)
      return list === undefined ? openDetails(item) : open(list);
    setModal(closed);
    if (list === undefined)
      void switchServer(server.machineIdentifier, home, { kind: "Details", item });
    else void switchServer(server.machineIdentifier, list);
  }

  /** Swap in a pin list. Pins are account-wide, so they apply whichever server is shown. */
  function setPinned(token: string, pinned: readonly PinnedSource[]) {
    account.edits.pins += 1;
    account.changeCatalog(
      (ready) => ready.session.token === token,
      (now) => ({ ...now, pinned }),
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
    if (Result.isSuccess(result)) {
      settled("Pins");
      return setPinned(token, result.success);
    }
    if (account.current()?.session.token !== token) return;
    setPinned(token, before);
    say(
      "Pins",
      Problem.of(result.failure, {
        before: `${source.title || "That library"} was not ${action === "pin" ? "pinned" : "unpinned"}.`,
      }),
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
    if (Result.isFailure(room))
      return say("Room", Problem.of(room.failure, { before: "The room was not created." }));
    const turn = page.begin();
    await enterRoom(room.success, item, catalog.server, "push", turn);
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
      run: () => openSettings("appearance"),
    },
    {
      id: "playback",
      label: "Playback settings",
      icon: "settings",
      keywords: ["preferences", "quality", "audio", "subtitles", "language", "auto play"],
      run: () => openSettings("playback"),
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
          : // `/library/movies` shows a library too, which the sidebar knows by its key.
            view.kind === "Library" && activeSectionKey !== undefined
            ? { kind: "Section", sectionKey: activeSectionKey }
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
              href: Route.format({
                kind: "Section",
                sectionKey: library.section.key,
                server: here,
              }),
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
                href: Route.format({ kind: "Item", ratingKey, server: here }),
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
        return [
          { label: "Settings" },
          ...settingsPages
            .filter((settings) => settings.page === view.page)
            .map(({ title }) => ({ label: title })),
        ];
      case "Home":
        return [];
    }
  })();

  const viewName = PageName.of(view, activeLibraryTitle);
  const stageName = ((): string => {
    switch (stage.kind) {
      case "None":
        return viewName;
      case "Details":
        return PageName.item(detailed?.ratingKey === stage.item.ratingKey ? detailed : stage.item);
      case "Playing":
        return PageName.playing(PageName.item(stage.planned.item));
      case "Together":
        return PageName.room(stage.joined.item);
    }
  })();

  /** Resolves to why Plex refused the switch, if it did. */
  async function switchToProfile(user: HomeUser, pin?: string) {
    const result = await runResult(client.home.switchUser(session, user, pin));
    if (Result.isFailure(result))
      return result.failure instanceof HomePinRejected
        ? Problem.of(result.failure)
        : Problem.of(result.failure, { before: "The profile did not change." });
    roomLinks.drop();
    account.openProfile(client, result.success);
    return undefined;
  }

  async function setWatched(item: MediaItem, watched: boolean) {
    const result = await runResult(
      watched
        ? client.scrobble(catalog.server, item.ratingKey)
        : client.unscrobble(catalog.server, item.ratingKey),
    );
    if (Result.isFailure(result)) {
      say(
        "Watched",
        Problem.of(result.failure, {
          before: `${item.title} was not marked ${watched ? "watched" : "unwatched"}.`,
        }),
      );
      return;
    }
    settled("Watched");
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
        <PageTitle name={modal.kind === "Palette" ? PageName.search : stageName} />
        <OfflineBanner />
        <div className="web-shell h-svh max-w-screen overflow-hidden overscroll-none">
          {/* The player covers the page, which nobody can use until it closes. */}
          <SidebarProvider
            className="h-full min-h-0 overflow-hidden"
            inert={stage.kind === "Playing"}
          >
            <AppSidebar
              session={session}
              server={catalog.server}
              current={currentRouteVal}
              {...libraryPicker}
              onNavigate={navigate}
              onSettings={openSettings}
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

              {account.reaching === null ? null : (
                <ReachBanner
                  state={account.reaching}
                  waiting={{ server: catalog.server.name }}
                  {...account.reachActions(client, session.token)}
                />
              )}

              <PageNotice problem={notices.problem} onDismiss={notices.dismiss} />
              <PageNotice problem={account.missing} onDismiss={account.dismissMissing} />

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
                  page={view.page}
                  onOpenPage={openSettings}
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
                  <HiddenHeading>{viewName}</HiddenHeading>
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
                    heading="h1"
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
                  <HiddenHeading>{viewName}</HiddenHeading>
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
              onSettings={() => openSettings("appearance")}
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
              onPlayNext={(item, leaving, quality) => playItem(item, "replace", leaving, quality)}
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

function GridPage({ children }: { readonly children: ReactNode }) {
  return (
    <main className="flex min-w-0 flex-1 flex-col px-4 py-4 pb-24 md:px-8 md:pb-10">
      {children}
    </main>
  );
}

export function Connect(props: {
  readonly error: Problem | null;
  readonly busy?: boolean | undefined;
  readonly pendingRoom: string | undefined;
  readonly emulatorOrigin?: string | undefined;
  readonly onLive: () => void;
  readonly onEmulator: (origin: string) => void;
}) {
  const [invalid, setInvalid] = useState<Problem | null>(null);
  function handleEmulator(origin: string) {
    const local = EmulatorSwitch.local(origin);
    if (local === undefined) {
      setInvalid(
        Problem.say(
          `The emulator has to run on this computer. Use the form ${EmulatorSwitch.defaultOrigin}.`,
        ),
      );
      return;
    }
    setInvalid(null);
    props.onEmulator(local);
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
        defaultEmulatorOrigin={props.emulatorOrigin ?? EmulatorSwitch.defaultOrigin}
        showEmulator={props.emulatorOrigin !== undefined}
        error={errorText}
        signingIn={props.busy === true}
        onPlexSignIn={props.onLive}
        onEmulatorConnect={handleEmulator}
      />
    </div>
  );
}
