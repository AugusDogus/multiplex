import { CSPProvider } from "@base-ui/react/csp-provider";
import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { Details } from "~/app/Details";
import type { Catalog, WatchlistState } from "~/app/Home";
import { LibraryTabs, LibraryView, ListView, type SectionRoute } from "~/app/LibraryView";
import { makePageCache } from "~/app/pageCache";
import { Route } from "~/app/router";
import { ServerImages } from "~/app/serverImages";
import type { LibraryRow, ServerGroup } from "~/app/serverLibraries";
import { Browsing } from "~/app/warm";
import type { Session } from "~/client/auth";
import type { Collection, MediaItem } from "~/client/library";
import { Button } from "~/components/ui/button";
import { SidebarInset, SidebarProvider } from "~/components/ui/sidebar";
import { TooltipProvider } from "~/components/ui/tooltip";
import { AppHeader } from "~/components/v1/AppHeader";
import { AppSidebar } from "~/components/v1/AppSidebar";
import { LibraryPivotTabs } from "~/components/v1/LibraryPivotTabs";
import { ThemePreferences } from "~/lib/themes/theme-preferences";
import { createDemoClient, demoServer } from "./demoClient";
import robin from "./robin.webp";
import { demoFilms } from "./films";

type Stage =
  | { readonly kind: "Library" }
  | { readonly kind: "Film"; readonly film: MediaItem }
  | { readonly kind: "Collection"; readonly collection: Collection };

const section = { key: "1", type: "movie", title: "Movies" } as const;
const start: SectionRoute = { kind: "Section", sectionKey: section.key, pivot: "library" };

const catalog: Catalog = {
  server: demoServer,
  libraries: [{ kind: "movies", section, items: demoFilms }],
  channels: [],
  continueWatching: [],
  hubs: [],
  pinned: [],
  // It has no playlists.
  pivots: { [section.key]: ["recommended", "library", "collections", "categories"] },
};

const moviesRow: LibraryRow = {
  source: {
    key: "demo",
    sourceType: "movies",
    machineIdentifier: demoServer.machineIdentifier,
    providerIdentifier: "com.plexapp.plugins.library",
    directoryID: section.key,
    title: section.title,
    serverFriendlyName: demoServer.name,
    isFullOwnedServer: true,
  },
  kind: "movies",
  title: section.title,
  serverName: demoServer.name,
  pinned: true,
  active: true,
};

const groups: readonly ServerGroup[] = [
  {
    server: demoServer,
    active: true,
    content: { kind: "Loaded", rows: [moviesRow], liveTv: false },
  },
];

const noWatchlist: WatchlistState = { kind: "Unknown" };
const refused = () => Promise.resolve(false);
const nothing = () => {};

/**
 * The library of the app, live in the page: its own sidebar, header, tabs, grids and film pages,
 * with twelve open films instead of a server. What needs a server says so and offers to sign in.
 */
export function Demo(props: {
  /** The dark palette it wears, by its id, or the app's own. */
  readonly theme: string | null;
  readonly onSignIn: () => void;
  readonly onSignInLikely: () => void;
  readonly onTogether: () => void;
}) {
  const client = useMemo(createDemoClient, []);
  const [cache] = useState(() => makePageCache());
  const [route, setRoute] = useState<SectionRoute>(start);
  const [stage, setStage] = useState<Stage>({ kind: "Library" });
  const [wish, showWish] = useState<string>();
  /** Says what needs an account, next to the button for it. */
  const setWish = (text: string | undefined) => {
    showWish(text);
    if (text !== undefined) props.onSignInLikely();
  };
  const page = useRef<HTMLElement>(null);
  const session = useMemo(
    (): Session => ({
      token: "",
      user: {
        id: 1,
        uuid: "demo",
        username: "robin",
        title: "Robin",
        email: "robin@example.com",
        thumb: new URL(robin, window.location.href).href,
      },
    }),
    [],
  );

  useEffect(() => {
    // Newer browsers answer with a promise, which is not a way to clean up.
    void page.current?.scrollTo(0, 0);
  }, [stage, route]);

  // The page around it has colors of its own, so the palette of the app may be the document's.
  const { theme } = props;
  useEffect(() => {
    const sheet = new CSSStyleSheet();
    sheet.replaceSync(ThemePreferences.css({ ...ThemePreferences.empty, dark: theme }));
    document.adoptedStyleSheets.push(sheet);
    return () => {
      document.adoptedStyleSheets = document.adoptedStyleSheets.filter((one) => one !== sheet);
    };
  }, [theme]);

  useEffect(() => {
    if (wish === undefined) return;
    const timer = setTimeout(() => setWish(undefined), 7000);
    return () => clearTimeout(timer);
  }, [wish]);

  const openLibrary = useCallback((to: SectionRoute = start) => {
    setStage({ kind: "Library" });
    setRoute(to);
  }, []);
  const actions = {
    onSelect: (film: MediaItem) => setStage({ kind: "Film", film }),
    onPlay: () => setWish("Sign in to play what is on your server."),
    onWatchTogether: props.onTogether,
  };
  const pivots = LibraryTabs.pivots(catalog, section.key, route);
  const movies = { label: section.title, href: Route.format(start), onClick: () => openLibrary() };

  return (
    // The page's security policy blocks them; `globals.css` has the rules instead.
    <CSPProvider disableStyleElements>
      <TooltipProvider>
        <ServerImages client={client} server={demoServer}>
          <Browsing client={client} server={demoServer} cache={cache}>
            <SidebarProvider
              // Closed where it would leave room for only one poster.
              defaultOpen={window.matchMedia("(width >= 64rem)").matches}
              className="h-full min-h-0 overflow-hidden"
            >
              <AppSidebar
                session={session}
                server={demoServer}
                servers={[]}
                homeUsers={[]}
                onSwitchProfile={() => Promise.resolve(undefined)}
                onSwitchServer={nothing}
                current={start}
                groups={groups}
                pins={[moviesRow]}
                pinning={null}
                onNavigate={() => openLibrary({ ...start, pivot: "recommended" })}
                onOpenServerSection={() => openLibrary()}
                onOpenLiveTv={nothing}
                onOpenWatchlist={() => setWish("Sign in to see your watchlist.")}
                onTogglePin={nothing}
                onRetryServer={nothing}
                onSettings={() => setWish("Sign in to change settings.")}
                onSignOut={nothing}
              />
              <SidebarInset
                ref={page}
                className="h-full w-0 min-w-0 flex-1 overflow-x-hidden overflow-y-auto md:h-[calc(100%-1rem)]"
              >
                <AppHeader
                  breadcrumbs={
                    stage.kind === "Library"
                      ? [{ label: section.title }]
                      : [
                          movies,
                          {
                            label:
                              stage.kind === "Film" ? stage.film.title : stage.collection.title,
                          },
                        ]
                  }
                  center={
                    stage.kind === "Library" ? (
                      <LibraryPivotTabs
                        pivots={pivots}
                        active={LibraryTabs.pivot(route, pivots)}
                        routeOf={(pivot) => ({ ...start, pivot })}
                        onSelect={openLibrary}
                      />
                    ) : undefined
                  }
                  onSearch={() => setWish("Sign in to search your server.")}
                  onHome={() => openLibrary()}
                />
                {stage.kind === "Film" ? (
                  <Details
                    key={stage.film.ratingKey}
                    client={client}
                    catalog={catalog}
                    item={stage.film}
                    watchlist={noWatchlist}
                    {...actions}
                    onOpenPerson={nothing}
                    onOpenKey={nothing}
                    onMarked={cache.mark}
                    onSetWatchlist={refused}
                    onRemoveFromContinueWatching={refused}
                  />
                ) : stage.kind === "Collection" ? (
                  <div className="flex min-w-0 flex-1 flex-col px-4 pt-4 md:px-8">
                    <ListView
                      client={client}
                      server={demoServer}
                      list={{ kind: "Collection", collection: stage.collection }}
                      shape="poster"
                      onBack={() => openLibrary({ ...start, pivot: "collections" })}
                      {...actions}
                    />
                  </div>
                ) : (
                  <LibraryView
                    client={client}
                    catalog={catalog}
                    route={route}
                    onRoute={openLibrary}
                    onOpenCollection={(collection) => setStage({ kind: "Collection", collection })}
                    onOpenPlaylist={nothing}
                    onOpenHub={() => openLibrary()}
                    onTune={nothing}
                    {...actions}
                  />
                )}
              </SidebarInset>
            </SidebarProvider>
            {wish === undefined ? null : (
              <div role="status" className="glass-panel bg-(--glass-popover) site-wish">
                {wish}
                <Button type="button" size="sm" onClick={props.onSignIn}>
                  Sign in
                </Button>
              </div>
            )}
          </Browsing>
        </ServerImages>
      </TooltipProvider>
    </CSPProvider>
  );
}
