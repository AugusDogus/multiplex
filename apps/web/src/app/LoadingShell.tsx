/** The whole app before anything has answered: a skeleton of the page that its address names. */
import { Command, Home as HomeIcon } from "lucide-react";
import { Skelly } from "use-skelly/react";
import type { VerifiedServer } from "../client/discovery";
import {
  Sidebar,
  SidebarContent,
  SidebarFooter,
  SidebarGroup,
  SidebarHeader,
  SidebarInset,
  SidebarMenu,
  SidebarMenuButton,
  SidebarMenuItem,
  SidebarProvider,
  SidebarTrigger,
} from "../components/ui/sidebar";
import { Skeleton } from "../components/ui/skeleton";
import { cn } from "../lib/utils";
import { type Catalog, Home } from "./Home";
import { GridSkelly, ListSkelly } from "./Loading";
import { DetailsSkelly, RowsSkelly } from "./pageSkeletons";
import { PageName, PageTitle } from "./PageTitle";
import type { Route } from "./router";

const placeholderServer: VerifiedServer = {
  machineIdentifier: "loading",
  name: "Plex Server",
  uri: "",
  accessToken: "",
  local: true,
  relay: false,
};

const placeholderCatalog: Catalog = {
  server: placeholderServer,
  libraries: [],
  channels: [],
  continueWatching: [],
  hubs: [],
  pinned: [],
};

const noop = () => {};

/** A film, a player and a room are known by a number only, which is no name for a tab. */
const nameOf = (route: Route | undefined) =>
  route === undefined
    ? PageName.of({ kind: "Home" }, undefined)
    : route.kind === "Item" || route.kind === "Watch" || route.kind === "Room"
      ? undefined
      : PageName.of(route, undefined);

/** A page of its kind, before anything in it is known. */
function PageSkelly({ route }: { readonly route: Route | undefined }) {
  const label = "Loading this page";
  switch (route?.kind) {
    case "Item":
      return <DetailsSkelly />;
    case "Library":
    case "Section": {
      const pivot = (route.kind === "Section" ? route.pivot : undefined) ?? "recommended";
      return (
        <div className="flex min-w-0 flex-1 flex-col gap-6 px-4 py-4 md:px-8">
          {pivot === "recommended" ? (
            <RowsSkelly shape="poster" label={label} />
          ) : (
            <GridSkelly
              name={`multiplex-${pivot}`}
              shape={pivot === "categories" ? "category" : "poster"}
              label={label}
            />
          )}
        </div>
      );
    }
    case "Hub":
    case "Watchlist":
    case "Person":
    case "Collection":
      return (
        <div className="flex min-w-0 flex-1 flex-col px-4 pt-6 md:px-8">
          <GridSkelly name="multiplex-page" shape="poster" label={label} />
        </div>
      );
    case "Rooms":
    case "Settings":
      return (
        <div className="flex min-w-0 flex-1 flex-col px-4 pt-6 md:px-8">
          <ListSkelly name="multiplex-list-page" count={3} label={label} />
        </div>
      );
    default:
      return (
        <Home
          catalog={placeholderCatalog}
          watchlist={{ kind: "Unknown" }}
          onSelectWatchlist={noop}
          onSelect={noop}
          onPlay={noop}
          onRestart={noop}
          onWatchTogether={noop}
          onOpenHub={noop}
          onOpenWatchlist={noop}
          loading
        />
      );
  }
}

/** The page as a skeleton, until there is something to show. */
export function LoadingShell(props: {
  /** The server it opens, if this browser remembers. */
  readonly server?: string | undefined;
  /** What the address names, if it names anything. */
  readonly route: Route | undefined;
}) {
  const { route } = props;
  const hasTabs = route?.kind === "Library" || route?.kind === "Section";
  return (
    <div className="h-svh max-w-screen overflow-hidden overscroll-none">
      <PageTitle name={nameOf(route)} />
      <span role="status" className="sr-only">
        Loading your libraries
      </span>
      <SidebarProvider className="h-full min-h-0 overflow-hidden">
        <Sidebar variant="inset" collapsible="icon">
          <SidebarHeader>
            <SidebarMenu>
              <SidebarMenuItem>
                <SidebarMenuButton size="lg">
                  <div className="text-foreground flex aspect-square size-8 items-center justify-center rounded-lg">
                    <Command className="size-6" />
                  </div>
                  <div className="grid flex-1 text-left text-sm leading-tight">
                    <span className="truncate font-medium">Multiplex</span>
                    {props.server === undefined ? (
                      <Skeleton className="mt-1 h-3 w-16 rounded" />
                    ) : (
                      <span className="text-sidebar-muted-foreground truncate text-xs">
                        {props.server}
                      </span>
                    )}
                  </div>
                </SidebarMenuButton>
              </SidebarMenuItem>
            </SidebarMenu>
          </SidebarHeader>
          <SidebarContent>
            <Skelly name="sidebar-v1" loading visual="shimmer">
              <SidebarGroup>
                <SidebarMenu>
                  {["Home", "Movies", "TV Shows", "More"].map((item) => (
                    <SidebarMenuItem key={item}>
                      <SidebarMenuButton>
                        <HomeIcon />
                        <span>{item}</span>
                      </SidebarMenuButton>
                    </SidebarMenuItem>
                  ))}
                </SidebarMenu>
              </SidebarGroup>
            </Skelly>
          </SidebarContent>
          <SidebarFooter>
            <Skelly name="sidebar-footer-v1" loading visual="shimmer">
              <SidebarMenu>
                <SidebarMenuItem>
                  <SidebarMenuButton size="lg">
                    <div className="bg-muted size-8 rounded-lg" />
                    <div className="grid flex-1 gap-1 text-left text-sm leading-tight">
                      <span className="w-fit truncate font-medium">Your name</span>
                      <span className="w-fit truncate text-xs">your@address.example</span>
                    </div>
                  </SidebarMenuButton>
                </SidebarMenuItem>
              </SidebarMenu>
            </Skelly>
          </SidebarFooter>
        </Sidebar>

        <SidebarInset className="h-svh w-0 max-w-full min-w-0 flex-1 overflow-x-hidden overflow-y-auto overscroll-none md:h-[calc(100svh-1rem)]">
          <div className="@container shrink-0">
            <header className="border-b border-(--toolbar-border) bg-(--toolbar-background) px-4 text-(--toolbar-foreground) md:px-8">
              <div className={cn("flex h-16 items-center", hasTabs && "md:max-@4xl:h-12")}>
                <SidebarTrigger className="-ml-2 hidden md:inline-flex" />
                <div className="flex items-center gap-2 md:hidden">
                  <Command aria-hidden="true" className="size-6" />
                  <span className="text-base font-semibold tracking-tight">Multiplex</span>
                </div>
                <Skeleton className="ml-auto hidden h-8 w-56 rounded-lg md:block lg:w-64" />
              </div>
              {/* A library's tabs have a line of their own where they do not fit beside the rest. */}
              {hasTabs ? (
                <div className="h-11 @4xl:hidden">
                  <Skeleton className="h-9 w-full rounded-lg md:rounded-full" />
                </div>
              ) : null}
            </header>
          </div>
          <PageSkelly route={route} />
        </SidebarInset>
      </SidebarProvider>
    </div>
  );
}
