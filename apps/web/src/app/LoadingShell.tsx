/**
 * The app before anything has answered: its own frame around a skeleton of the page that the address
 * names. What is pressed in it counts, and the page that it opens is the one the app goes on with.
 */
import { type ReactNode, useEffect, useRef, useState } from "react";
import { useMediaQuery } from "~/hooks/use-media-query";
import { LibraryPivot } from "../client/browse";
import type { WebClient } from "../client/index";
import { SidebarInset, SidebarProvider } from "../components/ui/sidebar";
import { Skeleton } from "../components/ui/skeleton";
import { AppHeader } from "../components/v1/AppHeader";
import { AppSidebar } from "../components/v1/AppSidebar";
import { LibraryHeader } from "../components/v1/LibraryPickerDrawer";
import { LibraryPivotTabs } from "../components/v1/LibraryPivotTabs";
import { MobileNav } from "../components/v1/MobileNav";
import { SettingsView } from "../components/v1/SettingsView";
import { cn } from "../lib/utils";
import { currentRoute, write } from "./addressBar";
import { CommandPalette, ShortcutsDialog } from "./CommandPalette";
import { homeClass } from "./Home";
import { GridSkelly, ListSkelly } from "./Loading";
import type { LibraryRoute, SectionRoute } from "./LibraryView";
import { useOpenSearch } from "./openSearch";
import { type Page, viewOf } from "./page";
import {
  ControlsSkelly,
  DetailsSkelly,
  GuideSkelly,
  PlaylistSkelly,
  RowsSkelly,
  TabsSkelly,
} from "./pageSkeletons";
import { PageName, PageTitle } from "./PageTitle";
import { useRecentSearches } from "./recentSearches";
import { type Destination, Route } from "./router";
import { SearchPage } from "./SearchPage";
import { ServerFrame, ServerSkelly } from "./ServerFrame";
import { usePaletteActions, useShortcuts } from "./shortcuts";
import { type Remembered, Storage } from "./storage";
import { useTab } from "./tab";

const noop = () => {};
const label = "Loading this page";
const pageClass = "flex min-w-0 flex-1 flex-col px-4 pb-24 md:px-8 md:pb-10";

/** A film, a player and a room are known by a number only, which is no name for a tab. */
const nameOf = (route: Route) =>
  route.kind === "Item" || route.kind === "Watch" || route.kind === "Room"
    ? undefined
    : PageName.of(route, undefined);

function LibrarySkelly({ route }: { readonly route: LibraryRoute }) {
  if (route.kind === "Library" && route.media === "liveTv") return <GuideSkelly label={label} />;
  const pivot = (route.kind === "Section" ? route.pivot : undefined) ?? "recommended";
  const shape = route.kind === "Library" && route.media === "music" ? "square" : "poster";
  if (pivot === "recommended") return <RowsSkelly shape={shape} label={label} />;
  if (pivot === "library")
    return (
      <div className="flex flex-col gap-4">
        <ControlsSkelly />
        <GridSkelly name="multiplex-library-grid" shape={shape} label={label} />
      </div>
    );
  return (
    <div className="pt-2">
      <GridSkelly
        name={`multiplex-${pivot}`}
        shape={pivot === "categories" ? "category" : shape}
        label={label}
      />
    </div>
  );
}

/** A page of its kind, before anything in it is known. */
function PageSkelly(props: {
  readonly route: Route;
  readonly serverName: string | undefined;
  readonly onOpen: (route: Route) => void;
}) {
  const { route } = props;
  switch (route.kind) {
    case "Item":
      return <DetailsSkelly />;
    case "Library":
    case "Section":
      return (
        <div className={cn(pageClass, "pt-4")}>
          <LibrarySkelly route={route} />
        </div>
      );
    case "Person":
      return (
        <div className={cn(pageClass, "gap-8 pt-6")}>
          <header className="flex items-center gap-4 md:gap-6">
            <Skeleton className="size-24 shrink-0 rounded-full md:size-32" />
            <h1 className="min-w-0 text-2xl font-semibold tracking-tight wrap-anywhere md:text-4xl">
              {route.name}
            </h1>
          </header>
          <GridSkelly name="multiplex-person" shape="poster" label={label} />
        </div>
      );
    case "Hub":
    case "Watchlist":
    case "Collection":
      return (
        <div className={cn(pageClass, "pt-6")}>
          <GridSkelly name="multiplex-page" shape="poster" label={label} />
        </div>
      );
    case "Playlist":
      return (
        <div className={cn(pageClass, "pt-6")}>
          <PlaylistSkelly label={label} />
        </div>
      );
    case "Server":
      return (
        <ServerFrame name={props.serverName} route={route} onRoute={props.onOpen}>
          <ServerSkelly tab={route.tab} />
        </ServerFrame>
      );
    case "Rooms":
      return (
        <div className={cn(pageClass, "pt-6")}>
          <ListSkelly name="multiplex-list-page" label={label} />
        </div>
      );
    default:
      return (
        <div className={cn(homeClass, "px-4 md:px-8")}>
          <RowsSkelly shape="poster" label={label} />
        </div>
      );
  }
}

export function LoadingShell(props: {
  readonly client: WebClient;
  readonly page: Page;
  /** Who is signed in and which server opens, as far as this browser knows. */
  readonly user: Remembered | undefined;
  readonly serverName: string | undefined;
  /** The address is another one now. */
  readonly onMoved?: () => void;
  readonly onSignOut: () => void;
}) {
  const { client, page } = props;
  const isPhone = useMediaQuery("max-md");
  const [route, setRoute] = useState(() => currentRoute() ?? Route.home);
  const recent = useRecentSearches(props.user?.uuid);

  function follow() {
    const now = currentRoute() ?? Route.home;
    setRoute(now);
    page.follow(now);
    props.onMoved?.();
  }
  const latest = useRef(follow);
  latest.current = follow;
  useEffect(() => {
    const listener = () => latest.current();
    window.addEventListener("popstate", listener);
    return () => window.removeEventListener("popstate", listener);
  }, []);
  function open(to: Route) {
    write(to, "push");
    page.closeModal();
    follow();
  }
  const navigate = (to: Destination) =>
    open(
      to === "Home"
        ? Route.home
        : to === "Library"
          ? { kind: "Library", media: null }
          : { kind: "Rooms" },
    );
  const openSearch = useOpenSearch(page, route, open);
  useShortcuts(page, openSearch);
  const actions = usePaletteActions(page, { open });

  const isLibrary = route.kind === "Library" || route.kind === "Section";
  const routeOf = (pivot: LibraryPivot): SectionRoute => ({
    kind: "Section",
    sectionKey: route.kind === "Section" ? route.sectionKey : "",
    pivot,
    ...(route.kind === "Section" && route.server !== undefined ? { server: route.server } : {}),
  });
  const tabs: ReactNode =
    route.kind === "Section" ? (
      <LibraryPivotTabs
        pivots={LibraryPivot.literals}
        active={route.pivot ?? "recommended"}
        routeOf={routeOf}
        onSelect={open}
        {...(isPhone ? { look: "Line" as const } : {})}
      />
    ) : route.kind === "Library" && route.media !== "liveTv" ? (
      <TabsSkelly />
    ) : undefined;
  const account = {
    session: undefined,
    userName: props.user?.user,
    server: undefined,
    servers: [],
    homeUsers: [],
    onSwitchProfile: () => Promise.resolve(undefined),
    onSwitchServer: noop,
    onSignOut: props.onSignOut,
  };
  const picker = {
    current: route,
    groups: [],
    pinning: null,
    onOpenServerSection: noop,
    onOpenLiveTv: noop,
    onTogglePin: noop,
    onRetryServer: noop,
  };
  const tab = useTab(viewOf(route));
  const places = {
    current: route,
    onOpenLiveTv: noop,
    onOpenWatchlist: () => open({ kind: "Watchlist" }),
  };
  const last = Storage.library();

  return (
    <div className="h-svh max-w-screen overflow-hidden overscroll-none">
      <PageTitle name={page.modal.kind === "Palette" ? PageName.search : nameOf(route)} />
      <span role="status" className="sr-only">
        {props.serverName === undefined
          ? "Loading your libraries"
          : `Loading your libraries from ${props.serverName}`}
      </span>
      <SidebarProvider className="h-full min-h-0 overflow-hidden">
        <AppSidebar
          {...account}
          {...picker}
          serverName={props.serverName}
          pins={undefined}
          onOpenWatchlist={places.onOpenWatchlist}
          onNavigate={navigate}
          onSettings={(to) => open({ kind: "Settings", page: to })}
        />
        <SidebarInset className="h-svh w-0 max-w-full min-w-0 flex-1 overflow-x-hidden overflow-y-auto overscroll-none md:h-[calc(100svh-1rem)]">
          {isPhone && isLibrary ? (
            <LibraryHeader
              title={undefined}
              serverName={undefined}
              picker={{ ...picker, pins: [] }}
              places={places}
              tabs={tabs}
            />
          ) : isPhone && route.kind === "Search" ? null : (
            <AppHeader
              center={tabs}
              places={places}
              onSearch={openSearch}
              onHome={() => navigate("Home")}
            />
          )}
          {route.kind === "Search" ? (
            <SearchPage
              client={client}
              servers={undefined}
              catalog={undefined}
              search={page.search}
              recent={recent}
              onSelect={noop}
              onOpenCategory={noop}
            />
          ) : route.kind === "Settings" ? (
            <SettingsView
              page={route.page}
              account={account}
              onOpenPage={(to) => open({ kind: "Settings", page: to })}
            />
          ) : (
            <PageSkelly
              key={route.kind}
              route={route}
              serverName={props.serverName}
              onOpen={open}
            />
          )}
        </SidebarInset>
        <MobileNav
          account={{
            ...account,
            onSettings: () => open({ kind: "Settings", page: "appearance" }),
          }}
          tab={tab}
          picker={{ ...picker, pins: [] }}
          overlay={page.overlay}
          onOverlay={page.setOverlay}
          // One on another server, or of another profile, may not be there.
          lastLibrary={last?.server === Storage.server() ? last : undefined}
          onOpenLibrary={open}
          onNavigate={navigate}
          onSearch={openSearch}
        />
      </SidebarProvider>
      {page.modal.kind === "Palette" ? (
        <CommandPalette
          client={client}
          servers={undefined}
          actions={actions}
          text={page.search.text}
          onText={page.search.setText}
          recent={recent}
          onSelect={noop}
          onClose={page.closeModal}
        />
      ) : null}
      {page.modal.kind === "Shortcuts" ? <ShortcutsDialog onClose={page.closeModal} /> : null}
    </div>
  );
}
