/** Everything after the sign-in: puts the parts together, and draws the page they agree on. */
import type { Account } from "./account";
import { itemPages } from "./items";
import { navigation } from "./navigation";
import { playing } from "./playing";
import { roomPages } from "./roomPages";
import { isRoom, useRoomSeats } from "./roomSeats";
import type { Ready } from "./catalogCache";
import type { Page } from "./page";
import { usePins } from "./pins";
import { useProgress } from "./progress";
import type { Notices } from "./useNotice";
import { useWatchlist } from "./watchlist";
import { Result } from "effect";
import { type ReactNode, useEffect, useMemo, useRef, useState } from "react";
import { flushSync } from "react-dom";
import type { VerifiedServer } from "../client/discovery";
import { HomePinRejected } from "../client/errors";
import type { HomeUser } from "../client/home";
import { Library, MediaKind, type MediaItem } from "../client/library";
import type { PinnedSource } from "../client/pinnedSources";
import { Problem } from "../client/problem";
import { SidebarInset, SidebarProvider } from "../components/ui/sidebar";
import { AppHeader, type AppHeaderBreadcrumb } from "../components/v1/AppHeader";
import { AppSidebar } from "../components/v1/AppSidebar";
import { LibraryHeaderDropdown } from "../components/v1/LibraryPickerDrawer";
import { LibraryPivotTabs } from "../components/v1/LibraryPivotTabs";
import { MobileNav } from "../components/v1/MobileNav";
import { OfflineBanner } from "../components/v1/OfflineBanner";
import { SettingsView } from "../components/v1/SettingsView";
import { ReachBanner } from "./Reach";
import { type ThemeMode, useTheme } from "../lib/themes/use-theme";
import { Details, isListed } from "./Details";
import { LibraryTabs, LibraryView, ListView } from "./LibraryView";
import { Spinner } from "./Loading";
import { loadAccount, loadCatalog } from "./openAccount";
import { type Found, Palette, type PaletteAction } from "./palette";
import { PageActions } from "./pageActions";
import { PagedGrid } from "./PagedGrid";
import { PosterActionsProvider } from "./posterActions";
import { type Destination, Route, type SettingsPage, settingsPages } from "./router";
import { runResult } from "./run";
import { ServerGroups, useServerLibraries } from "./serverLibraries";
import { ServerImages } from "./serverImages";
import { Storage } from "./storage";
import { PageNotice } from "./PageNotice";
import { HiddenHeading, PageName, PageTitle } from "./PageTitle";
import { Panels } from "./Panels";
import { HomeWithRooms, Rooms } from "./Rooms";
import { WatchlistGrid } from "./WatchlistGrid";
import { currentRoute, write } from "./addressBar";
import { deadLink, linkUnreachable, onHome, unknownPage } from "./linkProblems";
import { closed, home, idle, routeOf, type Stage, type Turn, type View, viewOf } from "./page";
import { useHomeUsers } from "./useHomeUsers";
import { pageDrawn } from "./viewTransition";
import { prepare, SoloPlayer, TogetherSession } from "./Watch";

const typing = (event: KeyboardEvent) =>
  event.target instanceof Element &&
  event.target.closest("input, textarea, select, [contenteditable]") !== null;

export function SignedIn(props: {
  readonly ready: Ready;
  /** `Cached` shows what was here last time, until the server answers. */
  readonly freshness: "Cached" | "Live";
  readonly account: Account;
  readonly page: Page;
  readonly notices: Notices;
}) {
  const { ready: current, freshness, account, page, notices } = props;
  const { client, session, catalog, servers } = current;
  const { view, stage, modal, status, setView, setModal, setStatus } = page;
  const { say, settle: settled } = notices;
  const watchlist = useWatchlist(current, account, notices);
  const pins = usePins(current, account, notices);
  const progress = useProgress(current, account, notices);
  const seats = useRoomSeats(current, notices);
  const nav = navigation(current, page, seats, notices);
  const items = itemPages(current, page, nav, notices);
  const player = playing(current, page, nav, items, notices);
  const rooms = roomPages(current, account, page, nav, seats, notices);
  const { settle, go, open, stay } = nav;
  /** The open item in full, which names its library and parents for the breadcrumbs. */
  const [detailed, setDetailed] = useState<MediaItem>();
  /** Applies an address to the Ready app; set during render so it always sees the latest state. */
  const onRoute = useRef<(route: Route | undefined, mode: "replace" | "none") => void>(() => {});
  /** What the page can do, as of the latest render, behind functions that never change. */
  const latestActions = useRef<PageActions | null>(null);
  const [pageActions] = useState(() => PageActions.through(latestActions));
  const posterActions = useMemo(
    () => ({
      isWatched: Library.isWatched,
      hasWatchProgress: Library.hasWatchProgress,
      isOnWatchlist: (item: MediaItem) => isListed(watchlist.state, item),
      onSetWatched: pageActions.onSetWatched,
      onToggleWatchlist: pageActions.onToggleWatchlist,
      onAddToPlaylist: pageActions.onAddToPlaylist,
      onGetInfo: pageActions.onGetInfo,
      revision: progress.revision,
    }),
    [pageActions, watchlist.state, progress.revision],
  );
  const routed = useRef(false);
  onRoute.current = () => {};

  useEffect(() => {
    // A page still being drawn would otherwise land on top of the one Back returned to.
    const listener = () => void pageDrawn.then(() => onRoute.current(currentRoute(), "none"));
    window.addEventListener("popstate", listener);
    return () => window.removeEventListener("popstate", listener);
  }, []);

  // Restore the address once per sign-in, on the first frame the app can draw it. A room waits
  // for the live server list, since it may play from a server the snapshot does not know.
  useEffect(() => {
    if (routed.current) return;
    const route = currentRoute();
    if (route?.kind === "Room" && freshness === "Cached") return;
    routed.current = true;
    onRoute.current(route, "replace");
  }, [current, freshness]);

  const serverLibraries = useServerLibraries(client, session.token, servers);

  // The phone's Library button returns to the library last open on this server.
  const browsing = catalog.server.machineIdentifier;
  const openSection = view.kind === "Section" ? view.sectionKey : undefined;
  useEffect(() => {
    if (openSection !== undefined) Storage.saveLibrary(browsing, openSection);
  }, [browsing, openSection]);

  const appearance = useTheme();
  const homeUsers = useHomeUsers(client, session);

  // A kind the live catalog does not have (removed, or another server's) falls back to the
  // Library's first tab, so the address never names a tab that is not shown.
  const missingKind =
    freshness === "Live" &&
    view.kind === "Library" &&
    view.media !== null &&
    !LibraryTabs.available(catalog).includes(view.media)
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
    freshness === "Live" && view.kind === "Section" && !LibraryTabs.has(catalog, view.sectionKey)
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
  useEffect(() => {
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
  }, []);
  const here = catalog.server.machineIdentifier;

  const openSettings = (to: SettingsPage) => open({ kind: "Settings", page: to });
  const openLibrary = (media: MediaKind | null) => open({ kind: "Library", media });

  function navigate(destination: Destination) {
    if (destination === "Home") open(home);
    else if (destination === "Library") openLibrary(null);
    else open({ kind: "Rooms" });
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
      if (freshness === "Cached") routed.current = false;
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
        return void items.resolve(route.ratingKey).then((result) => {
          if (turn.isOver()) return;
          if (Result.isFailure(result))
            return fallBack(deadLink(result.failure, catalog.server.name, onHome));
          settle(backdrop, { kind: "Details", item: result.success });
        });
      case "Watch":
        return void items.resolve(route.ratingKey).then(async (result) => {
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
        if (isRoom(page.latestStage(), route.roomId)) return;
        return void rooms.open(route.roomId, "replace", turn).then((opened) => {
          if (!opened && !turn.isOver())
            write(Route.on(routeOf(view, page.latestStage()), here), "replace");
        });
    }
  };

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
    if (item !== undefined) items.remember(item.success);
    flushSync(() => {
      settle(viewOf(route), idle);
      account.openCatalog(session.token, opened.success, pinEdit);
    });
    onRoute.current(route, mode);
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
    if (next.kind === "Details") items.remember(next.item);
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
      return list === undefined ? items.open(item) : open(list);
    setModal(closed);
    if (list === undefined)
      void switchServer(server.machineIdentifier, home, { kind: "Details", item });
    else void switchServer(server.machineIdentifier, list);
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

  const groups = ServerGroups.of({
    session,
    servers,
    catalog,
    sections: serverLibraries.sections,
  });
  const libraryPicker = {
    groups,
    pins: ServerGroups.pins(groups, catalog.pinned),
    pinning: pins.saving,
    onOpenServerSection: openServerSection,
    onOpenLiveTv: () => openLibrary("liveTv"),
    onTogglePin: (source: PinnedSource, isPinned: boolean) =>
      void pins.toggle(source, isPinned ? "unpin" : "pin"),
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
                onClick: () => void items.openByKey(ratingKey),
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
    account.openProfile(client, result.success);
    return undefined;
  }

  latestActions.current = {
    onSelect: items.open,
    onSelectWatchlist: (entry) => void items.openWatchlisted(entry),
    onPlay: (item) => void player.play(item),
    onWatchTogether: (item) => setModal({ kind: "Invite", item }),
    onOpenHub: ({ key, title }) => {
      if (key !== undefined) open({ kind: "Hub", key, title });
    },
    onOpenWatchlist: () => open({ kind: "Watchlist" }),
    onOpenRoom: (id) => void rooms.open(id, "push"),
    onRemoveFromContinueWatching: (item) => void progress.removeFromContinueWatching(item),
    onSetWatched: (item, watched) => void progress.setWatched(item, watched),
    onToggleWatchlist: (item, on) => void watchlist.set(item, on),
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
              onSignOut={account.signOut}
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
                    onClose={() => nav.back()}
                    onLeave={() => {
                      seats.leave(stage.joined.room.id);
                      nav.back();
                    }}
                    onProgressSaved={progress.refresh}
                  />
                </ServerImages>
              ) : stage.kind === "Details" ? (
                <Details
                  key={stage.item.ratingKey}
                  client={client}
                  catalog={catalog}
                  item={stage.item}
                  watchlist={watchlist.state}
                  onSelect={items.open}
                  onPlay={player.play}
                  onWatchTogether={(item) => setModal({ kind: "Invite", item })}
                  onChanged={progress.refresh}
                  onLoaded={setDetailed}
                  onSetWatchlist={watchlist.set}
                  onRemoveFromContinueWatching={progress.removeFromContinueWatching}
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
                  onSelect={items.open}
                  onPlay={player.play}
                  onWatchTogether={(item) => setModal({ kind: "Invite", item })}
                  onTune={player.tune}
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
                    onSelect={items.open}
                    onPlay={player.play}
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
                    onBack={() => nav.back(home)}
                    onDeleted={() => {}}
                    onSelect={items.open}
                    onPlay={player.play}
                    onWatchTogether={(item) => setModal({ kind: "Invite", item })}
                  />
                </GridPage>
              ) : view.kind === "Watchlist" ? (
                <GridPage>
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
                  onOpen={(id) => void rooms.open(id, "push")}
                />
              ) : (
                <HomeWithRooms
                  client={client}
                  session={session}
                  revision={seats.revision}
                  catalog={catalog}
                  watchlist={watchlist.state}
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
              onSignOut={account.signOut}
            />
          </SidebarProvider>

          {stage.kind === "Playing" ? (
            <SoloPlayer
              key={stage.planned.item.ratingKey}
              client={client}
              server={catalog.server}
              planned={stage.planned}
              onClose={() => nav.back()}
              onPlayNext={player.playNext}
              onProgressSaved={progress.refresh}
            />
          ) : null}
          <Panels
            ready={current}
            modal={modal}
            actions={actions}
            onFound={openFound}
            onStartRoom={rooms.start}
            onClose={page.closeModal}
          />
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
