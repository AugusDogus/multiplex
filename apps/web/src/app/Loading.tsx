import { Command, Home as HomeIcon, Loader2 } from "lucide-react";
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
import { PageTitle } from "./PageTitle";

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

/** Animated inline spinner (never bare ellipsis loading text). */
export function Spinner(props: { readonly label?: string; readonly className?: string }) {
  return (
    <span className="inline-flex items-center" role="status">
      <Loader2 className={cn("size-4 animate-spin", props.className)} aria-hidden="true" />
      {props.label ? <span className="sr-only">{props.label}</span> : null}
    </span>
  );
}

/** Shape-matched shimmer grid for library sections, collections, and playlists. */
export function GridSkelly(props: {
  readonly name: string;
  readonly shape: "poster" | "square" | "photo" | "category";
  readonly label: string;
}) {
  const boxClass =
    props.shape === "square"
      ? "aspect-square"
      : props.shape === "photo"
        ? "aspect-[4/3]"
        : "aspect-[160/240]";
  return (
    <Skelly name={props.name} loading visual="shimmer">
      <div aria-busy="true">
        <span className="sr-only" role="status">
          {props.label}
        </span>
        {props.shape === "category" ? (
          <div className="grid grid-cols-1 gap-4 sm:grid-cols-2 lg:grid-cols-3">
            {Array.from({ length: 9 }, (_, idx) => (
              <div key={idx} className="bg-muted aspect-video rounded-lg" />
            ))}
          </div>
        ) : (
          <div className="grid grid-cols-3 gap-x-3 gap-y-5 sm:grid-cols-[repeat(auto-fill,minmax(176px,1fr))] sm:gap-x-5 sm:gap-y-7">
            {Array.from({ length: 12 }, (_, idx) => (
              <div key={idx} className="flex w-full flex-col gap-2">
                <div className={cn("bg-muted rounded-md", boxClass)} />
                <div className="bg-muted h-4 w-3/4 rounded" />
                <div className="bg-muted h-3 w-1/2 rounded" />
              </div>
            ))}
          </div>
        )}
      </div>
    </Skelly>
  );
}

/** Shape-matched shimmer list for seasons, episodes, friends, and rooms. */
export function ListSkelly(props: {
  readonly name: string;
  readonly count: number;
  readonly label: string;
}) {
  return (
    <Skelly name={props.name} loading visual="shimmer">
      <div aria-busy="true">
        <span className="sr-only" role="status">
          {props.label}
        </span>
        <div className="flex flex-col gap-3">
          {Array.from({ length: props.count }, (_, idx) => (
            <div
              key={idx}
              className="bg-card/60 flex items-center justify-between gap-4 rounded-xl border p-3.5"
            >
              <div className="flex flex-col gap-2">
                <div className="bg-muted h-4 w-44 rounded" />
                <div className="bg-muted h-3 w-28 rounded" />
              </div>
              <div className="bg-muted h-8 w-20 rounded-lg" />
            </div>
          ))}
        </div>
      </div>
    </Skelly>
  );
}

/** The page as a skeleton, until there is something to show. */
export function LoadingShell(props: {
  /** The server it opens, if this browser remembers. */
  readonly server?: string | undefined;
}) {
  return (
    <div className="h-svh max-w-screen overflow-hidden overscroll-none">
      <PageTitle name="Home" />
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
          <header className="sticky top-0 z-30 flex h-16 shrink-0 items-center border-b border-(--toolbar-border) bg-(--toolbar-background) px-4 text-(--toolbar-foreground) md:px-8">
            <SidebarTrigger className="-ml-2 hidden md:inline-flex" />
            <div className="flex items-center gap-2 md:hidden">
              <Command aria-hidden="true" className="size-6" />
              <span className="text-base font-semibold tracking-tight">Multiplex</span>
            </div>
            <Skeleton className="ml-auto hidden h-8 w-56 rounded-lg md:block lg:w-64" />
          </header>
          <Home
            catalog={placeholderCatalog}
            watchlist={{ kind: "Unknown" }}
            onSelectWatchlist={noop}
            onSelect={noop}
            onPlay={noop}
            onWatchTogether={noop}
            onOpenHub={noop}
            onOpenWatchlist={noop}
            loading
          />
        </SidebarInset>
      </SidebarProvider>
    </div>
  );
}
