/** Everything after the sign-in: puts the parts together, and draws the page they agree on. */
import { Result } from "effect";
import { type ReactNode, useCallback, useEffect, useMemo, useRef, useState } from "react";
import { HomePinRejected } from "../client/errors";
import type { HomeUser } from "../client/home";
import type { MediaItem } from "../client/library";
import type { PinnedSource } from "../client/pinnedSources";
import { PlayQueue } from "../client/playQueue";
import { Problem } from "../client/problem";
import { SidebarInset, SidebarProvider } from "../components/ui/sidebar";
import { AppHeader } from "../components/v1/AppHeader";
import { AppSidebar } from "../components/v1/AppSidebar";
import { LibraryHeaderDropdown } from "../components/v1/LibraryPickerDrawer";
import { LibraryPivotTabs } from "../components/v1/LibraryPivotTabs";
import { MobileNav } from "../components/v1/MobileNav";
import { OfflineBanner } from "../components/v1/OfflineBanner";
import { SettingsView } from "../components/v1/SettingsView";
import type { Account } from "./account";
import { useAddress } from "./address";
import { breadcrumbs } from "./breadcrumbs";
import { Ready, titleOn } from "./catalogCache";
import { Details, isListed } from "./Details";
import { Dock } from "./Dock";
import { useHomeRefresh } from "./homeRefresh";
import { itemPages } from "./items";
import { type LibraryRoute, LibraryTabs, LibraryView, ListView } from "./LibraryView";
import { Spinner } from "./Loading";
import { useMusic } from "./music";
import { MusicPlayer } from "./MusicPlayer";
import { navigation } from "./navigation";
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
import { ReachBanner } from "./Reach";
import { roomPages } from "./roomPages";
import { HomeWithRooms, Rooms } from "./Rooms";
import { useRoomSeats } from "./roomSeats";
import { type Destination, Route } from "./router";
import { cn } from "../lib/utils";
import { runResult } from "./run";
import { useScrollPlace } from "./scrollPlace";
import { ServerImages } from "./serverImages";
import { ServerGroups, useServerLibraries } from "./serverLibraries";
import { useServerPages } from "./serverPages";
import { usePaletteActions, useShortcuts } from "./shortcuts";
import { Storage } from "./storage";
import { useHomeUsers } from "./useHomeUsers";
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
}) {
  const { ready: atHome, account, page, notices } = props;
  /** As the page on screen sees it: that can be on another server than Home. */
  const ready = useMemo(() => Ready.at(atHome, page.server), [atHome, page.server]);
  const { client, session, catalog, servers } = ready;
  const homeServer = atHome.catalog.server;
  const { view, stage, modal } = page;

  const watchlist = useWatchlist(ready, account, notices);
  const pins = usePins(ready, account, notices);
  // Another account or profile starts with nothing: this is gone with the one it was for.
  const caches = useMemo(() => makePageCaches(), [session.token]);
  const everywhere = useMemo(() => ({ servers, caches }), [servers, caches]);
  const here = catalog.server.machineIdentifier;
  const cache = caches.of(here);
  const progress = useProgress(ready, account, cache, notices);
  const seats = useRoomSeats(ready, notices);
  const nav = navigation(ready, page, seats, notices);
  const items = itemPages(ready, cache, page, nav, notices);
  const player = playing(ready, page, nav, items);
  const rooms = roomPages(ready, account, page, nav, seats, notices);
  const serverLibraries = useServerLibraries(
    client,
    session.token,
    servers,
    homeServer.machineIdentifier,
  );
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
  useShortcuts(page);
  const paletteActions = usePaletteActions(page, nav);
  const homeUsers = useHomeUsers(client, session);
  /** The open item in full, which names its library and parents for the breadcrumbs. */
  const [loaded, setLoaded] = useState<{ readonly on: string; readonly item: MediaItem }>();
  const setDetailed = useCallback((item: MediaItem) => setLoaded({ on: here, item }), [here]);
  const detailed = loaded?.on === here ? loaded.item : undefined;

  useHomeRefresh(
    props.freshness === "Live" && view.kind === "Home" && stage.kind === "None",
    () => void progress.look(),
  );

  /** Plays `item`, or the episode it goes on with, and after a song what follows it in `list`. */
  async function start(item: MediaItem, list?: readonly MediaItem[]) {
    if (item.type === "track") return music.play(item, list);
    const watched = await episodeOf(item, "Play", `${item.title} could not start.`);
    if (watched !== undefined) await player.play(watched);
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
   * What is watched of `item`: itself, or the episode that a show or season goes on with. Without
   * one it says so, after what `failed`; nothing, when something else was asked for meanwhile.
   */
  async function episodeOf(item: MediaItem, topic: "Play" | "Room", failed: string) {
    if (!hasEpisodes(item)) return item;
    const resume = resumeEpisode(item, catalog.continueWatching);
    if (resume !== undefined) return resume;
    const turn = page.begin();
    page.setStatus(`Finding the next episode of ${item.title}`);
    const found = await runResult(nextEpisode(client, catalog.server, item));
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
  async function inviteTo(item: MediaItem) {
    const watched = await episodeOf(item, "Room", `${item.title} could not be opened together.`);
    if (watched !== undefined) page.setModal({ kind: "Invite", item: watched });
  }
  const watchTogether = (item: MediaItem) => void inviteTo(item);

  const pageActions = usePageActions({
    onSelect: (item) => items.open(item),
    onSelectWatchlist: (entry) => void items.openWatchlisted(entry),
    onPlay: play,
    onRestart: (item) => void player.play(item, "Start"),
    onWatchTogether: watchTogether,
    onOpenHub: ({ key, title }) => nav.open({ kind: "Hub", key, title }),
    onOpenWatchlist: () => nav.open({ kind: "Watchlist" }),
    onOpenRoom: (id) => void rooms.open(id, "push"),
    onRemoveRoom: seats.remove,
    onRemoveFromContinueWatching: (item) => void progress.removeFromContinueWatching(item),
    onSetWatched: (item, watched) => void progress.setWatched(item, watched),
    onToggleWatchlist: (item, on) => void watchlist.set(item, on),
    onAddToPlaylist: (item) => page.setModal({ kind: "Playlist", item }),
    onGetInfo: (item) => page.setModal({ kind: "Info", item }),
    onQueue: (item, end) => void music.queue(item, end),
  });
  /** What may join the queue changes only as music starts and stops, and with the server. */
  const queueServer = music.playing?.server.machineIdentifier;
  const posterActions = useMemo(
    () => ({
      isOnWatchlist: (item: MediaItem) => isListed(watchlist.state, item),
      onSetWatched: pageActions.onSetWatched,
      onToggleWatchlist: pageActions.onToggleWatchlist,
      onAddToPlaylist: pageActions.onAddToPlaylist,
      onGetInfo: pageActions.onGetInfo,
      canQueue: (item: MediaItem) => queueServer === here && PlayQueue.accepts(item),
      onQueue: pageActions.onQueue,
    }),
    [pageActions, watchlist.state, queueServer, here],
  );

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
  /** The page of an item, which stays as it was behind a photo opened from it. */
  const opened =
    stage.kind === "Details" ? stage.item : stage.kind === "Photo" ? stage.behind : undefined;
  const activeLibraryTab =
    opened === undefined &&
    stage.kind !== "Together" &&
    stage.kind !== "Opening" &&
    libraryRoute !== undefined
      ? LibraryTabs.select(LibraryTabs.of(catalog), libraryRoute)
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
  const isCovered =
    stage.kind === "Playing" || stage.kind === "Listening" || stage.kind === "Photo";
  const scrollPlace = useScrollPlace(
    isCovered ? undefined : Route.format(Route.on(routeOf(view, stage), here)),
  );
  const crumbs = breadcrumbs(page, detailed, activeLibraryTitle, catalog, nav, items);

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
    const result = await runResult(client.home.switchUser(session, user, pin));
    if (Result.isFailure(result))
      return result.failure instanceof HomePinRejected
        ? Problem.of(result.failure)
        : Problem.of(result.failure, { before: "The profile did not change." });
    account.openProfile(client, result.success);
    return undefined;
  }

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
                    session={session}
                    server={homeServer}
                    current={current}
                    {...libraryPicker}
                    onNavigate={navigate}
                    onSettings={(to) => nav.open({ kind: "Settings", page: to })}
                    onSignOut={account.signOut}
                  />

                  <SidebarInset
                    {...scrollPlace}
                    className="h-svh w-0 max-w-full min-w-0 flex-1 overflow-x-hidden overflow-y-auto overscroll-none md:h-[calc(100svh-1rem)]"
                  >
                    <AppHeader
                      breadcrumbs={crumbs}
                      center={
                        activeSectionKey !== undefined && libraryRoute !== undefined ? (
                          <LibraryPivotTabs
                            pivots={pivots}
                            active={LibraryTabs.pivot(libraryRoute, pivots)}
                            routeOf={(pivot) => ({
                              kind: "Section",
                              sectionKey: activeSectionKey,
                              pivot,
                            })}
                            onSelect={(route) => nav.go(route)}
                          />
                        ) : undefined
                      }
                      mobile={
                        activeLibraryTitle ? (
                          <LibraryHeaderDropdown
                            libraryTitle={activeLibraryTitle}
                            server={catalog.server}
                            current={current}
                            {...libraryPicker}
                          />
                        ) : undefined
                      }
                      trailing={page.status ? <Spinner label={page.status} /> : undefined}
                      onSearch={() => page.setModal({ kind: "Palette" })}
                      onHome={() => navigate("Home")}
                    />

                    {account.reaching === null ? null : (
                      <ReachBanner
                        state={account.reaching}
                        waiting={{ server: homeServer.name }}
                        {...account.reachActions(client, session.token)}
                      />
                    )}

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
                          {...(stage.joined.follows ? { follows: stage.joined.follows } : {})}
                          onOpenNext={rooms.openNext(stage.joined)}
                          onLeave={() => {
                            seats.leave(stage.joined.room.id);
                            nav.back();
                          }}
                          onProgressSaved={progress.refresh}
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
                        session={session}
                        server={homeServer}
                        servers={servers}
                        homeUsers={homeUsers}
                        onSwitchServer={(id) => void elsewhere.moveHome(id)}
                        onSwitchProfile={switchToProfile}
                      />
                    ) : view.kind === "Library" || view.kind === "Section" ? (
                      <LibraryView
                        client={client}
                        catalog={catalog}
                        route={view}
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
                    ) : view.kind === "Hub" ? (
                      <GridPage startsWith="Posters">
                        <HiddenHeading>{viewName}</HiddenHeading>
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
                            watchlist={watchlist.state}
                            servers={servers}
                            onOpenRoom={pageActions.onOpenRoom}
                            onRemoveRoom={pageActions.onRemoveRoom}
                            onSelect={pageActions.onSelect}
                            onSelectWatchlist={pageActions.onSelectWatchlist}
                            onPlay={pageActions.onPlay}
                            onRestart={pageActions.onRestart}
                            onWatchTogether={pageActions.onWatchTogether}
                            onRemoveFromContinueWatching={pageActions.onRemoveFromContinueWatching}
                            onOpenHub={pageActions.onOpenHub}
                            onOpenWatchlist={pageActions.onOpenWatchlist}
                          />
                        </Browsing>
                      </ServerImages>
                    )}
                    <Dock notices={notices}>
                      <MusicPlayer
                        music={music}
                        isOpen={stage.kind === "Listening"}
                        onOpen={() => listen("push")}
                        onMinimize={() => nav.back()}
                        onProgressSaved={() => void progress.refresh("Quiet")}
                      />
                    </Dock>
                  </SidebarInset>

                  <MobileNav
                    session={session}
                    server={homeServer}
                    servers={servers}
                    current={current}
                    {...libraryPicker}
                    lastLibrary={
                      lastLibrary && ServerGroups.has(groups, lastLibrary) ? lastLibrary : undefined
                    }
                    onOpenLibrary={(library) => elsewhere.openLibrary(library.server, library)}
                    homeUsers={homeUsers}
                    onSwitchProfile={switchToProfile}
                    onNavigate={navigate}
                    onSearch={() => page.setModal({ kind: "Palette" })}
                    onSettings={() => nav.open({ kind: "Settings", page: "appearance" })}
                    onSwitchServer={(id) => void elsewhere.moveHome(id)}
                    onSignOut={account.signOut}
                  />
                </SidebarProvider>

                {stage.kind === "Playing" ? (
                  <SoloPlayer
                    key={titleOn(here, stage.item.ratingKey)}
                    client={client}
                    server={catalog.server}
                    playing={stage}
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
                  onFound={elsewhere.openFound}
                  onStartRoom={rooms.start}
                  onAdded={(playlist, said) => {
                    cache.playlistFilled(playlist.ratingKey);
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
