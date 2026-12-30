import { MoreHorizontal, Pin, PinOff, Radio, RefreshCw, TriangleAlert } from "lucide-react";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import type { LibraryRow, ServerGroup } from "~/app/serverLibraries";
import { useRest } from "~/app/useRest";
import { useWarmLibrary } from "~/app/warm";
import { type PinnedSource, SidebarPins } from "~/client/pinnedSources";
import { Menu, MenuItem, MenuPopup, MenuTrigger } from "~/components/ui/menu";
import {
  SidebarGroup,
  SidebarGroupLabel,
  SidebarMenu,
  SidebarMenuAction,
  SidebarMenuButton,
  SidebarMenuItem,
  SidebarMenuSkeleton,
} from "~/components/ui/sidebar";
import { Spinner } from "~/components/ui/spinner";
import { Tooltip, TooltipContent, TooltipTrigger } from "~/components/ui/tooltip";
import { cn } from "~/lib/utils";
import { libraryIcon } from "./libraryIcon";

export interface LibraryRowActions {
  readonly current: Route;
  /** The pin being saved to Plex, on whichever server it is. */
  readonly pinning: PinnedSource | null;
  readonly onOpenServerSection: (machineIdentifier: string, sectionKey: string) => void;
  readonly onTogglePin: (source: PinnedSource, isPinned: boolean) => void;
}

/** Whether another of `rows` has the same title on another server, so that only that tells them apart. */
export const hasTwin = (row: LibraryRow, rows: readonly LibraryRow[]) =>
  rows.some(
    (other) =>
      other.source.machineIdentifier !== row.source.machineIdentifier &&
      other.title.toLowerCase() === row.title.toLowerCase(),
  );

export const isCurrentRow = (row: LibraryRow, current: Route) =>
  row.active && current.kind === "Section" && current.sectionKey === row.source.directoryID;

export const rowKey = ({ source }: LibraryRow) =>
  `${source.machineIdentifier}:${source.providerIdentifier}:${source.directoryID}`;

/** A library's address, which names its server too. */
export const libraryHref = ({ source }: LibraryRow) =>
  Route.format({
    kind: "Section",
    sectionKey: source.directoryID,
    server: source.machineIdentifier,
  });

/** A server's Live TV, which its address names for the same reason. */
export const liveTvHref = (server: string) =>
  Route.format({ kind: "Library", media: "liveTv", server });

export const isLiveTvOpen = (group: ServerGroup, current: Route) =>
  group.active && current.kind === "Library" && current.media === "liveTv";

/** One library on any server, with its hover `...` Pin/Unpin menu. */
export function SidebarLibraryItem({
  row,
  namesServer = false,
  current,
  pinning,
  onOpenServerSection,
  onTogglePin,
}: LibraryRowActions & { readonly row: LibraryRow; readonly namesServer?: boolean }) {
  const { source, title } = row;
  const Icon = libraryIcon(row.kind);
  const open = () => onOpenServerSection(source.machineIdentifier, source.directoryID);
  const warm = useWarmLibrary();
  const rest = useRest(() => warm(source.machineIdentifier, source.directoryID));
  return (
    <SidebarMenuItem {...rest}>
      <SidebarMenuButton
        isActive={isCurrentRow(row, current)}
        render={<a href={libraryHref(row)} onClick={(event) => InAppLink.follow(event, open)} />}
      >
        <Icon />
        <span className="truncate">
          {title}
          {namesServer ? (
            <span className="text-sidebar-muted-foreground"> {row.serverName}</span>
          ) : null}
        </span>
      </SidebarMenuButton>
      <SidebarSourceMenu
        title={namesServer ? `${title} ${row.serverName}` : title}
        isPinned={row.pinned}
        isPending={pinning !== null && SidebarPins.same(pinning, source)}
        disabled={pinning !== null}
        onToggle={() => onTogglePin(source, row.pinned)}
      />
    </SidebarMenuItem>
  );
}

function SidebarSourceMenu({
  title,
  isPinned,
  isPending,
  disabled,
  onToggle,
}: {
  readonly title: string;
  readonly isPinned: boolean;
  readonly isPending: boolean;
  readonly disabled: boolean;
  readonly onToggle: () => void;
}) {
  return (
    <Menu>
      <MenuTrigger
        render={
          <SidebarMenuAction showOnHover disabled={disabled} aria-label={`${title} options`} />
        }
      >
        {isPending ? <Spinner className="size-3.5" /> : <MoreHorizontal />}
      </MenuTrigger>
      {/* Beside its row, so it never covers the one below. */}
      <MenuPopup side="right" align="start">
        <MenuItem onClick={onToggle}>
          {isPinned ? <PinOff /> : <Pin />}
          <span>{isPinned ? "Unpin" : "Pin"}</span>
        </MenuItem>
      </MenuPopup>
    </Menu>
  );
}

export interface SidebarAllProps extends LibraryRowActions {
  readonly groups: readonly ServerGroup[];
  readonly onOpenLiveTv: (machineIdentifier: string) => void;
  readonly onRetryServer: (machineIdentifier: string) => void;
}

/** Every discovered server with its libraries inline, as v1's More page listed them. */
export function SidebarAll({ groups, onOpenLiveTv, onRetryServer, ...actions }: SidebarAllProps) {
  return groups.map((group) => (
    <ServerLibraryGroup
      key={group.server.machineIdentifier}
      group={group}
      onOpenLiveTv={onOpenLiveTv}
      onRetryServer={onRetryServer}
      {...actions}
    />
  ));
}

function ServerLibraryGroup({
  group,
  onOpenLiveTv,
  onRetryServer,
  ...actions
}: Omit<SidebarAllProps, "groups"> & { readonly group: ServerGroup }) {
  const { server, content } = group;
  if (content.kind === "Loading")
    return (
      <SidebarGroup aria-busy="true">
        <SidebarGroupLabel className="gap-2">
          <span className="truncate">{server.name}</span>
          <Spinner className="size-3" aria-label={`Loading ${server.name} libraries`} />
        </SidebarGroupLabel>
        <SidebarMenuSkeleton showIcon />
      </SidebarGroup>
    );

  if (content.kind === "Failed")
    return (
      <SidebarGroup>
        <div className="flex items-center justify-between">
          <SidebarGroupLabel className="min-w-0 flex-1 shrink gap-2">
            <span className="truncate">{server.name}</span>
            <Tooltip>
              <TooltipTrigger render={<span className="inline-flex shrink-0" />}>
                <TriangleAlert className="text-sidebar-muted-foreground size-3.5" />
                <span className="sr-only">Server offline</span>
              </TooltipTrigger>
              <TooltipContent className="max-w-xs">{content.message}</TooltipContent>
            </Tooltip>
          </SidebarGroupLabel>
          <RetryServerButton
            serverName={server.name}
            retrying={content.retrying}
            onRetry={() => onRetryServer(server.machineIdentifier)}
          />
        </div>
        <p className="text-sidebar-muted-foreground px-2 pb-1 text-xs">Server offline</p>
      </SidebarGroup>
    );

  return (
    <SidebarGroup>
      <SidebarGroupLabel>
        <span className="truncate">{server.name}</span>
      </SidebarGroupLabel>
      {content.rows.length === 0 && !content.liveTv ? (
        <p className="text-sidebar-muted-foreground px-2 pb-1 text-xs">No libraries found</p>
      ) : (
        <SidebarMenu>
          {content.rows.map((row) => (
            <SidebarLibraryItem key={rowKey(row)} row={row} {...actions} />
          ))}
          {content.liveTv ? (
            <SidebarMenuItem>
              <SidebarMenuButton
                isActive={isLiveTvOpen(group, actions.current)}
                render={
                  <a
                    href={liveTvHref(server.machineIdentifier)}
                    onClick={(event) =>
                      InAppLink.follow(event, () => onOpenLiveTv(server.machineIdentifier))
                    }
                  />
                }
              >
                <Radio />
                <span>Live TV</span>
              </SidebarMenuButton>
            </SidebarMenuItem>
          ) : null}
        </SidebarMenu>
      )}
    </SidebarGroup>
  );
}

/** Asks an offline server for its libraries again; the icon spins while it does. */
export function RetryServerButton({
  serverName,
  retrying,
  onRetry,
}: {
  readonly serverName: string;
  readonly retrying: boolean;
  readonly onRetry: () => void;
}) {
  return (
    <button
      type="button"
      onClick={onRetry}
      disabled={retrying}
      aria-busy={retrying ? true : undefined}
      aria-label={retrying ? `Reconnecting to ${serverName}` : `Retry connection to ${serverName}`}
      className="text-muted-foreground hover:bg-accent hover:text-foreground flex size-7 shrink-0 items-center justify-center rounded-md disabled:opacity-50"
    >
      <RefreshCw className={cn("size-4", retrying && "animate-spin")} />
    </button>
  );
}
