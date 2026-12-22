import { Command, Home as HomeIcon, Loader2, Search } from "lucide-react";
import { Skelly } from "use-skelly/react";
import type { VerifiedServer } from "../client/discovery";
import { Button } from "../components/ui/button";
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
import { cn } from "../lib/utils";
import { type Catalog, Home } from "./Home";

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
  readonly shape: "poster" | "square" | "channel" | "photo";
  readonly label: string;
}) {
  const boxClass =
    props.shape === "square"
      ? "h-[160px] w-[160px]"
      : props.shape === "channel"
        ? "h-[136px] w-[240px]"
        : "h-[240px] w-[160px]";
  return (
    <Skelly name={props.name} loading visual="shimmer">
      <div aria-busy="true">
        <span className="sr-only" role="status">
          {props.label}
        </span>
        <div className="grid grid-cols-[repeat(auto-fill,minmax(160px,1fr))] gap-4">
          {Array.from({ length: 12 }, (_, idx) => (
            <div key={idx} className="flex flex-col gap-2">
              <div className={cn("bg-muted rounded-md", boxClass)} />
              <div className="bg-muted h-4 w-3/4 rounded" />
              <div className="bg-muted h-3 w-1/2 rounded" />
            </div>
          ))}
        </div>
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

/**
 * Shape-matched v1 loading shell using `use-skelly` animated shimmers inside the exact inset
 * sidebar + sticky header + poster carousel layout. Never renders bare static loading text.
 */
export function LoadingShell(props: { readonly label: string }) {
  return (
    <div className="h-svh max-w-screen overflow-hidden overscroll-none">
      <span className="sr-only" role="status">
        {props.label}
      </span>
      <SidebarProvider className="h-full min-h-0 overflow-hidden">
        <Sidebar variant="inset" collapsible="icon">
          <SidebarHeader>
            <SidebarMenu>
              <SidebarMenuItem>
                <SidebarMenuButton size="lg">
                  <div className="text-foreground flex aspect-square size-8 items-center justify-center rounded-lg">
                    <Command className="size-5" />
                  </div>
                  <div className="grid flex-1 text-left text-sm leading-tight">
                    <span className="truncate font-medium">Multiplex</span>
                    <span className="text-sidebar-muted-foreground truncate text-xs">
                      Plex Media
                    </span>
                  </div>
                </SidebarMenuButton>
              </SidebarMenuItem>
            </SidebarMenu>
          </SidebarHeader>
          <SidebarContent>
            <Skelly name="sidebar-v1" loading visual="shimmer">
              <SidebarGroup>
                <SidebarMenu>
                  {["Home", "Movies", "TV Shows", "Watch Together", "More"].map((item) => (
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
                      <span className="truncate font-medium">Plex Account</span>
                      <span className="truncate text-xs">username</span>
                    </div>
                  </SidebarMenuButton>
                </SidebarMenuItem>
              </SidebarMenu>
            </Skelly>
          </SidebarFooter>
        </Sidebar>

        <SidebarInset className="h-svh w-0 max-w-full min-w-0 flex-1 overflow-x-hidden overflow-y-auto overscroll-none md:h-[calc(100svh-1rem)]">
          <header className="sticky top-0 z-30 flex h-16 shrink-0 items-center border-b border-(--toolbar-border) bg-(--toolbar-background) px-4 text-(--toolbar-foreground)">
            <SidebarTrigger className="-ml-1 hidden md:inline-flex" />
            <div className="ml-auto">
              <Button
                type="button"
                variant="outline"
                size="sm"
                disabled
                className="text-muted-foreground h-8 gap-2 rounded-lg bg-(--toolbar-control) px-2.5 text-sm font-normal"
              >
                <Search className="size-3.5" />
                <span className="hidden sm:inline">Search</span>
                <kbd className="bg-muted text-muted-foreground hidden rounded px-1.5 py-0.5 font-mono text-[10px] sm:inline-block">
                  ⌘K
                </kbd>
              </Button>
            </div>
          </header>
          <Home
            catalog={placeholderCatalog}
            watchlist={{ kind: "Unknown" }}
            onSelectWatchlist={noop}
            onSelect={noop}
            onPlay={noop}
            onWatchTogether={noop}
            onTune={noop}
            onOpenLibrary={noop}
            loading
          />
        </SidebarInset>
      </SidebarProvider>
    </div>
  );
}
