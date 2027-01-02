/** Everything after the sign-in: puts the parts together, and draws the page they agree on. */
import { Result } from "effect";
import {
  type ReactNode,
  useCallback,
  useEffect,
  useMemo,
  useRef,
  useState,
  useSyncExternalStore,
} from "react";
import type { HomeUser } from "../client/home";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import type { PinnedSource } from "../client/pinnedSources";
import { PlayQueue } from "../client/playQueue";
import { Problem } from "../client/problem";
import { SidebarInset, SidebarProvider } from "../components/ui/sidebar";
import { AppHeader } from "../components/v1/AppHeader";
import { AppSidebar } from "../components/v1/AppSidebar";
import { LibraryHeader } from "../components/v1/LibraryPickerDrawer";
import { LibraryPivotTabs } from "../components/v1/LibraryPivotTabs";
import { MobileNav } from "../components/v1/MobileNav";
import { OfflineBanner } from "../components/v1/OfflineBanner";
import { SettingsView } from "../components/v1/SettingsView";
import { Account as AccountFacts } from "../components/v1/account";
import type { Account } from "./account";
import { useAddress } from "./address";
import { breadcrumbs } from "./breadcrumbs";
import { Ready, titleOn } from "./catalogCache";
import { Details, isListed } from "./Details";
import { Dock, dockedClass } from "./Dock";
import { itemPages } from "./items";
import { type LibraryRoute, LibraryTabs, LibraryView, ListView } from "./LibraryView";
import { Spinner } from "./Loading";
import { useMusic } from "./music";
import { MusicPlayer } from "./MusicPlayer";
import { navigation } from "./navigation";
import { useOpenSearch } from "./openSearch";
import { home, idle, type Page, routeOf, type View } from "./page";
import { usePageActions } from "./pageActions";
import { hasEpisodes, nextEpisode, resumeEpisode } from "./nextEpisode";
import { makePageCaches } from "./pageCache";
import { PagedGrid } from "./PagedGrid";
import { PageNotice } from "./PageNotice";
import { HiddenHeading, PageName, PageTitle } from "./PageTitle";
import { Panels } from "./Panels";
import { DetailsSkelly } from "./pageSkeletons";
import { PeoplePictures } from "./pictures";
import { PersonPage } from "./PersonPage";
import { PlaylistPage } from "./PlaylistPage";
import { PhotoViewer } from "./PhotoViewer";
import { usePins } from "./pins";
import { playing } from "./playing";
import { PlayingSongProvider, PosterActionsProvider } from "./posterActions";
import { useProgress } from "./progress";
import { useRecentSearches } from "./recentSearches";
import { ReachBanner } from "./Reach";
import { roomPages } from "./roomPages";
import { HomeWithRooms, Rooms } from "./Rooms";
import { useRoomSeats } from "./roomSeats";
import { type Destination, Route } from "./router";
import { useMediaQuery } from "../hooks/use-media-query";
import { cn } from "../lib/utils";
import { runResult } from "./run";
import { ScrollAreaProvider, useScrollPlace } from "./scrollPlace";
import { SearchPage } from "./SearchPage";
import { ServerPage } from "./ServerPage";
import { ServerImages, useNotedPictures, useRenewImages } from "./serverImages";
import { ServerGroups, useServerLibraries } from "./serverLibraries";
import { useServerPages } from "./serverPages";
import { usePaletteActions, useShortcuts } from "./shortcuts";
import { Storage } from "./storage";
import { useTab } from "./tab";
import { useHomeUsers } from "./useHomeUsers";
import { UnsentPlaces } from "./unsentPlaces";
import type { Notices } from "./useNotice";
import { SoloPlayer, TogetherSession } from "./Watch";
import { Browsing } from "./warm";
import { useWatchlist } from "./watchlist";
import { WatchlistGrid } from "./WatchlistGrid";

export function SignedIn(props: {
  readonly ready: Ready;
  /** `Cached` shows what was here last time, until the server answers. */
  readonly freshness: "Cached" | "Live";
  readonly account: Account;
  readonly page: Page;
  readonly notices: Notices;
  /** Asks first. */
  readonly onSignOut: () => void;
}) {
  const { ready: atHome, account, page, notices } = props;
  /** As the page on screen sees it: that can be on another server than Home. */
  const ready = useMemo(() => Ready.at(atHome, page.server), [atHome, page.server]);
  const { client, session, catalog, servers } = ready;
  const homeServer = atHome.catalog.server;
  const { view, stage, modal } = page;
  const { watch } = account;

  const watchlist = useWatchlist(ready, account, notices);
  const pins = usePins(ready, account, notices);
  // Another account or profile starts with nothing: this is gone with the one it was for.
  const caches = useMemo(
    () => makePageCaches(watch.of, account.pageDisk(client, session.token)),
    [client, session.token, watch],
  );
  const everywhere = useMemo(() => ({ servers, caches }), [servers, caches]);
  const here = catalog.server.machineIdentifier;
  const cache = caches.of(here);
  const progressOn = useProgress(atHome, account, caches, notices);
  const progress = progressOn(catalog.server);
  const seats = useRoomSeats(ready, notices);
  const nav = navigation(ready, page, seats, notices);
  const items = itemPages(ready, caches, page, nav, notices);
  const player = playing(ready, page, nav, items);
  const rooms = roomPages(ready, account, page, nav, seats, notices);
  const serverLibraries = useServerLibraries(
    client,
    session.token,
    servers,
    homeServer.machineIdentifier,
  );
  const sendPlaces = useRef<(machineIdentifier: string) => void>(() => {});
  sendPlaces.current = (id) => {
    const server = Ready.catalogOf(atHome, id)?.server;
    if (server !== undefined && UnsentPlaces.has(server)) void progressOn(server).refresh("Quiet");
  };
  // What is on screen of a server that is back is read again, with the pictures that did not come.
  const renewImages = useRenewImages(client);
  const { retry: listAgain } = serverLibraries;
  useEffect(
    () =>
      watch.onBack((id) => {
        caches.of(id).expire();
        renewImages(id);
        listAgain(id);
        sendPlaces.current(id);
      }),
    [watch, caches, renewImages, listAgain],
  );
  // A place that a server was never told goes there as soon as a page of it is open.
  const isLive = props.freshness === "Live";
  useEffect(() => {
    if (isLive) sendPlaces.current(here);
  }, [isLive, here]);
  const homeId = homeServer.machineIdentifier;
  useEffect(() => watch.leaveUnwatched(), [watch, here, homeId]);
  const standing = useSyncExternalStore(watch.subscribe, () => watch.standing(here));
  const missing = useSyncExternalStore(watch.subscribe, () => watch.lacks(here));
  const elsewhere = useServerPages(
    atHome,
    account,
    page,
    nav,
    items,
    caches,
    serverLibraries.sections,
    notices,
  );
  const music = useMusic(ready, notices);
  useAddress(
    ready,
    homeServer.machineIdentifier,
    props.freshness,
    page,
    { nav, items, music, player, rooms, servers: elsewhere },
    notices,
  );
  const isPhone = useMediaQuery("max-md");
  const openSearch = useOpenSearch(page, routeOf(view, stage), nav.open);
  useShortcuts(page, openSearch);
  const paletteActions = usePaletteActions(page, nav);
  const recent = useRecentSearches(session.user.uuid);
  const homeUsers = useHomeUsers(client, session);
  /** The open item in full, which names its library and parents for the breadcrumbs. */
  const [loaded, setLoaded] = useState<{ readonly on: string; readonly item: MediaItem }>();
  const setDetailed = useCallback((item: MediaItem) => setLoaded({ on: here, item }), [here]);
  const detailed = loaded?.on === here ? loaded.item : undefined;

  /**
   * Plays `item`, or the episode it goes on with, and after a song what follows it in `list`. It
   * may be on another server than the page.
   */
  async function start(item: MediaItem, list?: readonly MediaItem[], on = catalog.server) {
    if (item.type === "track") return music.play(item, list, on);
    const watched = await episodeOf(item, on, "Play", `${item.title} could not start.`);
    if (watched === undefined) return;
    elsewhere.makeReady(on);
    await player.play(watched, "Resume", on);
  }
  const play = (item: MediaItem, list?: readonly MediaItem[]) => void start(item, list);

  // A film, a channel or a room takes the place of the music.
  const takesOver = stage.kind === "Together" || stage.kind === "Playing";
  const stopMusic = useRef(music.stop);
  stopMusic.current = music.stop;
  useEffect(() => {
    if (takesOver) stopMusic.current();
  }, [takesOver]);
  // The player's address is the one of the song it has.
  const song = music.playing?.song.ratingKey;
  const listening = stage.kind === "Listening" ? stage.ratingKey : undefined;
  const listen = (mode: "push" | "replace") => {
    if (music.playing === undefined) return;
    const { song: heard, server } = music.playing;
    const { ratingKey } = heard;
    nav.go(view, { kind: "Listening", ratingKey, server: server.machineIdentifier }, mode);
  };
  const follow = useRef<(ratingKey: string | undefined) => void>(() => {});
  follow.current = (ratingKey) => {
    if (ratingKey === undefined) nav.back();
    else listen("replace");
  };
  useEffect(() => {
    if (listening !== undefined && song !== listening) follow.current(song);
  }, [listening, song]);

  // The phone's Library button returns to the library last open, as it was.
  useEffect(() => {
    if (view.kind === "Section") Storage.saveLibrary(here, view);
  }, [here, view]);
  const lastLibrary = view.kind === "Section" ? { ...view, server: here } : Storage.library();

  /**
   * What is watched of `item` of `on`: itself, or the episode a show or season goes on with. Without
   * one it says so, after what `failed`; nothing, when something else was asked for meanwhile.
   */
  async function episodeOf(
    item: MediaItem,
    on: VerifiedServer,
    topic: "Play" | "Room",
    failed: string,
  ) {
    if (!hasEpisodes(item)) return item;
    const known = Ready.catalogOf(atHome, on.machineIdentifier);
    const resume = resumeEpisode(item, known?.continueWatching ?? []);
    if (resume !== undefined) return resume;
    const turn = page.begin();
    page.setStatus(`Finding the next episode of ${item.title}`);
    const found = await runResult(nextEpisode(client, on, item));
    if (turn.isOver()) return undefined;
    page.setStatus(null);
    if (Result.isSuccess(found) && found.success !== undefined) {
      notices.settle(topic);
      return found.success;
    }
    notices.say(
      topic,
      Result.isFailure(found)
        ? Problem.of(found.failure, { before: failed })
        : Problem.say(`${item.title} has no episodes to watch yet.`),
    );
    return undefined;
  }

  /** Picks friends for `item`, or for the episode that a show or season goes on with. */
  async function inviteTo(item: MediaItem, on = catalog.server) {
    const failed = `${item.title} could not be opened together.`;
    const watched = await episodeOf(item, on, "Room", failed);
    if (watched !== undefined) page.setModal({ kind: "Invite", item: watched, server: on });
  }
  const watchTogether = (item: MediaItem) => void inviteTo(item);

  const { page: pageActions, cardsOf } = usePageActions({
    page: {
      onOpenHub: ({ key, title }) => nav.open({ kind: "Hub", key, title }),
      onOpenRoom: (id) => void rooms.open(id, "push"),
      onRemoveRoom: seats.remove,
    },
    isHome: ({ machineIdentifier }) => machineIdentifier === homeId,
    connected: elsewhere.connected,
    cards: (server) => ({
      onSelect: (item) => elsewhere.openItem(item, server),
      onPlay: (item) => void start(item, undefined, server),
      onRestart: (item) => {
        elsewhere.makeReady(server);
        void player.play(item, "Start", server);
      },
      onWatchTogether: (item) => void inviteTo(item, server),
      onRemoveFromContinueWatching: (item) =>
        void progressOn(server).removeFromContinueWatching(item),
      onSetWatched: (item, watched) => void progressOn(server).setWatched(item, watched),
      onToggleWatchlist: (item, on) => void watchlist.set(item, on),
      onAddToPlaylist: (item) => page.setModal({ kind: "Playlist", item, server }),
      onGetInfo: (item) => page.setModal({ kind: "Info", item, server }),
      onQueue: (item, end) => void music.queue(item, end, server),
    }),
  });
  /** What may join the queue changes only as music starts and stops. */
  const queueServer = music.playing?.server.machineIdentifier;
  const ofServers = useMemo(
    () => ({
      client,
      caches,
      cardsOf,
      isOnWatchlist: (item: MediaItem) => isListed(watchlist.state, item),
      canQueueOn: (id: string) => (item: MediaItem) =>
        queueServer === id && PlayQueue.accepts(item),
    }),
    [client, caches, cardsOf, watchlist.state, queueServer],
  );
  const posterActions = useMemo(
    () => ({
      ...cardsOf(catalog.server),
      isOnWatchlist: ofServers.isOnWatchlist,
      canQueue: ofServers.canQueueOn(here),
    }),
    [cardsOf, catalog.server, ofServers, here],
  );
  const homeCards = cardsOf(homeServer);
  const lookAtHome = useRef(() => {});
  lookAtHome.current = () => void progressOn(homeServer).look();
  const [homeLook] = useState(() => () => lookAtHome.current());

  const groups = ServerGroups.of({
    session,
    servers,
    catalogOf: (id) => Ready.catalogOf(atHome, id),
    here,
    pinned: catalog.pinned,
    sections: serverLibraries.sections,
  });
  const libraryPicker = {
    groups,
    pins: ServerGroups.pins(groups, catalog.pinned),
    pinning: pins.saving,
    onOpenServerSection: (server: string, sectionKey: string) =>
      elsewhere.openLibrary(server, { kind: "Section", sectionKey }),
    onOpenLiveTv: (server: string) =>
      elsewhere.openLibrary(server, { kind: "Library", media: "liveTv", server }),
    onTogglePin: (source: PinnedSource, isPinned: boolean) =>
      void pins.toggle(source, isPinned ? "unpin" : "pin"),
    onRetryServer: serverLibraries.retry,
  };
  const openWatchlist = () => nav.open({ kind: "Watchlist" });
  const liveTvOn =
    atHome.catalog.channels.length > 0
      ? homeId
      : groups.find(({ content }) => content.kind === "Loaded" && content.liveTv)?.server
          .machineIdentifier;
  /** The library a list is in: the one it was opened from, else the one its titles name. */
  const [shelves, setShelves] = useState<ReadonlyMap<string, string>>(() => new Map());
  const shelfOf = (list: string) => shelves.get(titleOn(here, list));
  const shelve = (list: string, sectionKey: string) =>
    setShelves((now) => {
      const key = titleOn(here, list);
      return now.get(key) === sectionKey ? now : new Map(now).set(key, sectionKey);
    });
  /** The library page on screen, or the one that a collection or playlist on screen belongs to. */
  const libraryRoute = ((): LibraryRoute | undefined => {
    if (view.kind === "Library" || view.kind === "Section") return view;
    if (view.kind !== "Collection" && view.kind !== "Playlist") return undefined;
    const sectionKey = shelfOf(view.ratingKey);
    const pivot = view.kind === "Collection" ? "collections" : "playlists";
    return sectionKey !== undefined && LibraryTabs.has(catalog, sectionKey)
      ? { kind: "Section", sectionKey, pivot }
      : undefined;
  })();
  const lacks = stage.kind === "Opening" ? "All" : missing;
  /** The page of an item, which stays as it was behind a photo opened from it. */
  const opened =
    stage.kind === "Details" ? stage.item : stage.kind === "Photo" ? stage.behind : undefined;
  const activeLibraryTab =
    opened === undefined &&
    stage.kind !== "Together" &&
    stage.kind !== "Opening" &&
    libraryRoute !== undefined
      ? LibraryTabs.select(LibraryTabs.of(catalog), libraryRoute, catalog.partial)
      : undefined;
  const activeLibraryTitle = activeLibraryTab ? LibraryTabs.label(activeLibraryTab) : undefined;
  const activeSectionKey =
    activeLibraryTab?.kind === "Section" ? activeLibraryTab.library.section.key : undefined;
  const pivots =
    activeSectionKey !== undefined && libraryRoute !== undefined
      ? LibraryTabs.pivots(catalog, activeSectionKey, libraryRoute)
      : [];
  // `/library/movies` shows a library too, which the sidebar knows by its key.
  const shownView: View =
    libraryRoute !== undefined && activeSectionKey !== undefined
      ? { kind: "Section", sectionKey: activeSectionKey }
      : view;
  const current = routeOf(shownView, stage);
  /** What the sidebar marks: a title stands for the place it was opened from. */
  const place = stage.kind === "Together" ? current : shownView;
  const places = {
    current,
    liveTvOn,
    onOpenLiveTv: libraryPicker.onOpenLiveTv,
    onOpenWatchlist: openWatchlist,
  };
  const isCovered =
    stage.kind === "Playing" || stage.kind === "Listening" || stage.kind === "Photo";
  const shownAddress = isCovered ? undefined : Route.format(Route.on(routeOf(view, stage), here));
  const { scrollArea, box } = useScrollPlace(shownAddress);
  useNotedPictures(shownAddress);
  const tab = useTab(view);
  const crumbs = breadcrumbs(page, detailed, activeLibraryTitle, catalog, nav, items, tab);

  function navigate(destination: Destination) {
    if (destination === "Home") nav.open(home);
    else if (destination === "Library") nav.open({ kind: "Library", media: null });
    else nav.open({ kind: "Rooms" });
  }

  const viewName = PageName.of(view, activeLibraryTitle);
  const stageName = ((): string | undefined => {
    switch (stage.kind) {
      case "None":
        return viewName;
      case "Opening":
        return undefined;
      case "Details":
        return PageName.item(detailed?.ratingKey === stage.item.ratingKey ? detailed : stage.item);
      case "Photo":
        return PageName.item(stage.photo);
      case "Playing":
        return PageName.playing(PageName.item(stage.item));
      case "Listening":
        return PageName.playing(music.playing?.song.title ?? "Music");
      case "Together":
        return PageName.room(stage.joined.item);
    }
  })();

  /** Resolves to why Plex refused the switch, if it did. */
  async function switchToProfile(user: HomeUser, pin?: string) {
    page.setStatus("Switching profile");
    const problem = await account.switchProfile(client, session.token, user, pin);
    page.setStatus(null);
    return problem;
  }

  /** Home's when it is their own, else the first that is. */
  const ownServer = [homeServer, ...servers].find((server) =>
    AccountFacts.owns(session.user, server),
  )?.machineIdentifier;
  const accountActions = {
    session,
    server: homeServer,
    servers,
    homeUsers,
    onSwitchProfile: switchToProfile,
    onSwitchServer: (id: string) => void elsewhere.moveHome(id),
    onOpenServer: ownServer === undefined ? undefined : () => elsewhere.openServer(ownServer),
    onSignOut: props.onSignOut,
  };
  const tabs =
    activeSectionKey !== undefined && libraryRoute !== undefined ? (
      <LibraryPivotTabs
        pivots={pivots}
        active={LibraryTabs.pivot(libraryRoute, pivots)}
        routeOf={(pivot) => ({ kind: "Section", sectionKey: activeSectionKey, pivot })}
        onSelect={(route) => nav.go(route)}
        {...(isPhone ? { look: "Line" } : {})}
      />
    ) : undefined;
  /** Whether a library itself is on screen, and not something that is over it or in it. */
  const isLibrary = stage.kind === "None" && (view.kind === "Library" || view.kind === "Section");

  const banner =
    standing.kind === "Gone" ? (
      <ReachBanner
        key={here}
        state={standing.reaching}
        waiting={{ server: catalog.server.name }}
        lacks={lacks}
        // Another server is chosen for Home, not for a page that is on its own.
        actions={
          here === homeId
            ? { kind: "Home", ...account.reachActions(client, session.token) }
            : { kind: "Page", onTryAgain: () => watch.triesFor(here)?.again() }
        }
      />
    ) : null;

  return (
    <ServerImages client={client} server={catalog.server}>
      <Browsing client={client} server={catalog.server} cache={cache} elsewhere={everywhere}>
        <PeoplePictures client={client} session={session} homeUsers={homeUsers}>
          <PosterActionsProvider value={posterActions}>
            <PlayingSongProvider value={music.isPlaying}>
              <PageTitle name={modal.kind === "Palette" ? PageName.search : stageName} />
              <OfflineBanner />
              <div className="web-shell h-svh max-w-screen overflow-hidden overscroll-none">
                {/* The player and a photo cover the page, which nobody can use until they close. */}
                <SidebarProvider className="h-full min-h-0 overflow-hidden" inert={isCovered}>
                  <AppSidebar
                    {...accountActions}
                    current={place}
                    {...libraryPicker}
                    liveTvOn={liveTvOn}
                    onOpenWatchlist={openWatchlist}
                    onNavigate={navigate}
                    onSettings={(to) => nav.open({ kind: "Settings", page: to })}
                  />

                  <SidebarInset
                    {...box}
                    className="h-svh w-0 max-w-full min-w-0 flex-1 overflow-x-hidden overflow-y-auto overscroll-none md:h-[calc(100svh-1rem)]"
                  >
                    {isPhone && isLibrary && activeLibraryTitle !== undefined ? (
                      <LibraryHeader
                        title={activeLibraryTitle}
                        serverName={catalog.server.name}
                        picker={{ ...libraryPicker, current }}
                        status={page.status}
                        places={places}
                        tabs={tabs}
                      />
                    ) : isPhone && view.kind === "Search" && stage.kind === "None" ? null : (
                      <AppHeader
                        breadcrumbs={crumbs}
                        // Under a collection on a phone, its name and the way back are enough.
                        center={isPhone ? undefined : tabs}
                        places={places}
                        trailing={page.status ? <Spinner label={page.status} /> : undefined}
                        onSearch={openSearch}
                        onHome={() => navigate("Home")}
                      />
                    )}

                    {lacks === "All" ? banner : null}

                    {/* It stays, since it is what asks for what is missing and shows it then. */}
                    <div
                      className={
                        standing.kind === "Gone" && lacks === "All" ? "hidden" : "contents"
                      }
                    >
                      {stage.kind === "Together" ? (
                        <ServerImages client={client} server={stage.joined.server}>
                          <TogetherSession
                            key={stage.joined.room.id}
                            client={client}
                            server={stage.joined.server}
                            session={session}
                            reach={watch.of(stage.joined.server.machineIdentifier)}
                            room={stage.joined.room}
                            sync={stage.joined.sync}
                            item={stage.joined.item}
                            probe={stage.joined.probe}
                            {...(stage.joined.follows ? { follows: stage.joined.follows } : {})}
                            {...(stage.joined.goesOn ? { goesOn: stage.joined.goesOn } : {})}
                            onOpenNext={rooms.openNext(stage.joined)}
                            onLeave={() => {
                              seats.leave(stage.joined.room.id);
                              nav.back();
                            }}
                            onProgressSaved={progressOn(stage.joined.server).refresh}
                          />
                        </ServerImages>
                      ) : stage.kind === "Opening" ? (
                        <DetailsSkelly />
                      ) : opened !== undefined ? (
                        <Details
                          key={titleOn(here, opened.ratingKey)}
                          client={client}
                          catalog={catalog}
                          item={opened}
                          watchlist={watchlist.state}
                          onSelect={items.open}
                          onOpenKey={(ratingKey) => void items.openByKey(ratingKey)}
                          onPlay={play}
                          onWatchTogether={watchTogether}
                          onOpenPerson={(person) => nav.open(person)}
                          onMarked={progress.marked}
                          onLoaded={setDetailed}
                          onSetWatchlist={watchlist.set}
                          onRemoveFromContinueWatching={progress.removeFromContinueWatching}
                        />
                      ) : view.kind === "Settings" ? (
                        <SettingsView
                          page={view.page}
                          onOpenPage={(to) => nav.open({ kind: "Settings", page: to })}
                          account={accountActions}
                        />
                      ) : view.kind === "Server" ? (
                        <ServerPage
                          key={here}
                          client={client}
                          catalog={catalog}
                          user={session.user}
                          route={view}
                          onRoute={(route) => nav.go(route)}
                          onOpenKey={(ratingKey) => void items.openByKey(ratingKey)}
                        />
                      ) : view.kind === "Search" ? (
                        <SearchPage
                          client={client}
                          servers={servers}
                          catalog={catalog}
                          search={page.search}
                          recent={recent}
                          status={page.status}
                          onSelect={elsewhere.openFound}
                          onOpenCategory={nav.open}
                        />
                      ) : view.kind === "Library" || view.kind === "Section" ? (
                        <ScrollAreaProvider value={scrollArea}>
                          <LibraryView
                            client={client}
                            catalog={catalog}
                            route={view}
                            isPhone={isPhone}
                            onRoute={(route, mode) => nav.go(route, idle, mode)}
                            onSelect={items.open}
                            onPlay={play}
                            onWatchTogether={watchTogether}
                            onOpenHub={pageActions.onOpenHub}
                            onOpenCollection={(collection, sectionKey) => {
                              const { ratingKey, title } = collection;
                              shelve(ratingKey, sectionKey);
                              nav.open({ kind: "Collection", ratingKey, title, about: collection });
                            }}
                            onTune={player.tune}
                            onOpenPlaylist={(playlist, sectionKey) => {
                              const { ratingKey, title } = playlist;
                              shelve(ratingKey, sectionKey);
                              cache.playlist.offer(ratingKey, playlist);
                              nav.open({ kind: "Playlist", ratingKey, title });
                            }}
                          />
                        </ScrollAreaProvider>
                      ) : view.kind === "Hub" ? (
                        <GridPage startsWith="Posters">
                          <HiddenHeading>{viewName}</HiddenHeading>
                          <ScrollAreaProvider value={scrollArea}>
                            <PagedGrid
                              listKey={`hub:${view.key}`}
                              load={(options) => client.hubPage(catalog.server, view.key, options)}
                              label={view.title}
                              shape={LibraryTabs.rowShape(catalog, view.key)}
                              emptyMessage={`${view.title} is empty.`}
                              onSelect={items.open}
                              onPlay={play}
                              onWatchTogether={watchTogether}
                            />
                          </ScrollAreaProvider>
                        </GridPage>
                      ) : view.kind === "Collection" ? (
                        <GridPage startsWith="Words">
                          <ListView
                            key={titleOn(here, view.ratingKey)}
                            client={client}
                            server={catalog.server}
                            list={{ kind: "Collection", collection: { ...view, ...view.about } }}
                            heading="h1"
                            shape="poster"
                            onBack={() => nav.back(home)}
                            onLoaded={(titles) => {
                              const section = sectionOf(titles);
                              if (section !== undefined) shelve(view.ratingKey, String(section));
                            }}
                            onSelect={items.open}
                            onPlay={play}
                            onWatchTogether={watchTogether}
                          />
                        </GridPage>
                      ) : view.kind === "Playlist" ? (
                        <GridPage startsWith="Words">
                          <ScrollAreaProvider value={scrollArea}>
                            <PlaylistPage
                              key={titleOn(here, view.ratingKey)}
                              client={client}
                              server={catalog.server}
                              ratingKey={view.ratingKey}
                              title={view.title}
                              onBack={() => nav.back(libraryRoute ?? home)}
                              onRenamed={(title) => {
                                const renamed = { ...view, title };
                                page.setView(renamed);
                                nav.restoreAddress(renamed);
                              }}
                              onEdited={(problem) =>
                                problem === undefined
                                  ? notices.settle("Playlist")
                                  : notices.say("Playlist", problem)
                              }
                              onDeleted={() => nav.back(libraryRoute ?? home)}
                              onLoaded={(titles) => {
                                // One can hold titles of several libraries: it stays in the one it was
                                // opened from.
                                const section = sectionOf(titles);
                                if (section !== undefined && shelfOf(view.ratingKey) === undefined)
                                  shelve(view.ratingKey, String(section));
                              }}
                              onSelect={items.open}
                              onPlay={play}
                              onWatchTogether={watchTogether}
                            />
                          </ScrollAreaProvider>
                        </GridPage>
                      ) : view.kind === "Person" ? (
                        <PersonPage
                          key={titleOn(here, view.id)}
                          client={client}
                          catalog={catalog}
                          person={view}
                          onSelect={items.open}
                          onPlay={play}
                          onWatchTogether={watchTogether}
                        />
                      ) : view.kind === "Watchlist" ? (
                        <GridPage startsWith="Posters">
                          <HiddenHeading>{viewName}</HiddenHeading>
                          <WatchlistGrid
                            watchlist={watchlist.state}
                            onSelect={(entry) => void items.openWatchlisted(entry)}
                          />
                        </GridPage>
                      ) : view.kind === "Rooms" ? (
                        <Rooms
                          client={client}
                          session={session}
                          revision={seats.revision}
                          servers={servers}
                          onOpen={(id) => void rooms.open(id, "push")}
                          onRemove={seats.remove}
                        />
                      ) : (
                        // It stays on its own server under a player or photo from another one.
                        <ServerImages client={client} server={homeServer}>
                          <Browsing
                            client={client}
                            server={homeServer}
                            cache={caches.of(homeServer.machineIdentifier)}
                          >
                            <HomeWithRooms
                              client={client}
                              session={session}
                              revision={seats.revision}
                              catalog={atHome.catalog}
                              servers={servers}
                              of={ofServers}
                              isShown={view.kind === "Home" && stage.kind === "None"}
                              isLive={props.freshness === "Live"}
                              onLook={homeLook}
                              onRooms={account.keepRooms}
                              onBegunElsewhere={account.keepBegunElsewhere}
                              onOpenRoom={pageActions.onOpenRoom}
                              onRemoveRoom={pageActions.onRemoveRoom}
                              onSelect={homeCards.onSelect}
                              onPlay={homeCards.onPlay}
                              onWatchTogether={homeCards.onWatchTogether}
                              onOpenHub={pageActions.onOpenHub}
                            />
                          </Browsing>
                        </ServerImages>
                      )}
                    </div>
                    <Dock
                      notices={notices}
                      above={
                        <>
                          {banner === null || lacks === "All" ? null : (
                            <div className={dockedClass}>{banner}</div>
                          )}
                          <PageNotice
                            problem={account.missing}
                            onDismiss={account.dismissMissing}
                          />
                        </>
                      }
                    >
                      <MusicPlayer
                        music={music}
                        reachOf={watch.of}
                        isOpen={stage.kind === "Listening"}
                        onOpen={() => listen("push")}
                        onMinimize={() => nav.back()}
                        onProgressSaved={() => {
                          // A song that ended with the music leaves none.
                          const heardOn = music.playing?.server ?? catalog.server;
                          void progressOn(heardOn).refresh("Quiet");
                        }}
                      />
                    </Dock>
                  </SidebarInset>

                  <MobileNav
                    account={{
                      ...accountActions,
                      onSettings: () => nav.open({ kind: "Settings", page: "appearance" }),
                    }}
                    tab={tab}
                    picker={{ ...libraryPicker, current }}
                    overlay={page.overlay}
                    onOverlay={page.setOverlay}
                    lastLibrary={
                      lastLibrary && ServerGroups.has(groups, lastLibrary) ? lastLibrary : undefined
                    }
                    onOpenLibrary={(library) => elsewhere.openLibrary(library.server, library)}
                    onNavigate={navigate}
                    onSearch={openSearch}
                  />
                </SidebarProvider>

                {stage.kind === "Playing" ? (
                  <SoloPlayer
                    key={titleOn(here, stage.item.ratingKey)}
                    client={client}
                    server={catalog.server}
                    session={session}
                    reach={watch.of(here)}
                    playing={stage}
                    onStartRoom={(film) => rooms.startHere(film, catalog.server)}
                    onClose={() => nav.back()}
                    onPlayNext={player.playNext}
                    onProgressSaved={progress.refresh}
                  />
                ) : null}
                {stage.kind === "Photo" ? (
                  <PhotoViewer
                    client={client}
                    server={catalog.server}
                    photo={stage.photo}
                    list={stage.list}
                    onTurn={(photo) => items.open(photo, stage.list, "replace")}
                    onClose={() => items.closePhoto(stage.photo)}
                  />
                ) : null}
                <Panels
                  ready={ready}
                  modal={modal}
                  actions={paletteActions}
                  search={page.search}
                  recent={recent}
                  onFound={elsewhere.openFound}
                  onStartRoom={rooms.start}
                  onAdded={(playlist, said, server) => {
                    caches.of(server.machineIdentifier).playlistFilled(playlist.ratingKey);
                    page.closeModal();
                    notices.tell("Playlist", said);
                  }}
                  onClose={page.closeModal}
                />
              </div>
            </PlayingSongProvider>
          </PosterActionsProvider>
        </PeoplePictures>
      </Browsing>
    </ServerImages>
  );
}

/** The library that the titles of a list name. */
const sectionOf = (titles: readonly MediaItem[]) =>
  titles.find((item) => item.librarySectionID !== undefined)?.librarySectionID;

function GridPage(props: {
  /** Whether the page starts with words, which stand lower in their line than a poster would. */
  readonly startsWith: "Words" | "Posters";
  readonly children: ReactNode;
}) {
  return (
    <div
      className={cn(
        "flex min-w-0 flex-1 flex-col px-4 pb-24 md:px-8 md:pb-10",
        props.startsWith === "Words" ? "pt-4" : "pt-6",
      )}
    >
      {props.children}
    </div>
  );
}
