import { ArrowLeft, ChevronDown, Pin, PinOff, Radio, TriangleAlert } from "lucide-react";
import { type ReactNode, useState } from "react";
import { InAppLink } from "~/app/inAppLink";
import type { LibraryRow, ServerGroup } from "~/app/serverLibraries";
import { SidebarPins } from "~/client/pinnedSources";
import { Button } from "~/components/ui/button";
import {
  Drawer,
  DrawerDescription,
  DrawerFooter,
  DrawerHeader,
  DrawerPopup,
  DrawerTitle,
} from "~/components/ui/drawer";
import { Skeleton } from "~/components/ui/skeleton";
import { Spinner } from "~/components/ui/spinner";
import { cn } from "~/lib/utils";
import { HeaderPlaces, type Places } from "./HeaderPlaces";
import { libraryIcon } from "./libraryIcon";
import {
  isCurrentRow,
  isLiveTvOpen,
  libraryHref,
  type LibraryRowActions,
  liveTvHref,
  RetryServerButton,
  rowKey,
} from "./SidebarAll";

type View = "favorites" | "all";

export interface LibraryPickerProps extends LibraryRowActions {
  /** Every discovered server with its libraries. */
  readonly groups: readonly ServerGroup[];
  /** Pinned libraries on any server, in Plex order. */
  readonly pins: readonly LibraryRow[];
  readonly onOpenLiveTv: (machineIdentifier: string) => void;
  readonly onRetryServer: (machineIdentifier: string) => void;
}

export interface LibraryPickerDrawerProps extends LibraryPickerProps {
  readonly open: boolean;
  readonly onOpenChange: (open: boolean) => void;
}

const rowClass = (active: boolean) =>
  cn(
    "active:bg-accent/60 flex min-w-0 flex-1 items-center gap-3 rounded-lg px-3 py-3 text-left text-sm",
    active ? "bg-accent text-foreground font-semibold" : "text-foreground",
  );

export function LibraryPickerDrawer({
  open,
  onOpenChange,
  groups,
  pins,
  onOpenServerSection,
  onOpenLiveTv,
  onRetryServer,
  ...actions
}: LibraryPickerDrawerProps) {
  const [view, setView] = useState<View>("favorites");

  function handleOpenChange(nextOpen: boolean) {
    if (!nextOpen) setView("favorites");
    onOpenChange(nextOpen);
  }

  function openServerSection(machineIdentifier: string, sectionKey: string) {
    handleOpenChange(false);
    onOpenServerSection(machineIdentifier, sectionKey);
  }

  return (
    <Drawer open={open} onOpenChange={handleOpenChange}>
      {/* As tall for the pinned ones as for all. */}
      <DrawerPopup className="h-[70vh]" showBar>
        {view === "favorites" && pins.length > 0 ? (
          <>
            <DrawerHeader className="border-b text-left">
              <DrawerTitle>Pinned Libraries</DrawerTitle>
              <DrawerDescription>
                Quick access to the libraries you&apos;ve pinned.
              </DrawerDescription>
            </DrawerHeader>

            <div className="flex-1 overflow-y-auto px-2 py-2">
              <ul className="flex flex-col">
                {pins.map((row) => (
                  <DrawerLibraryItem
                    key={rowKey(row)}
                    row={row}
                    showServer
                    onOpenServerSection={openServerSection}
                    {...actions}
                  />
                ))}
              </ul>
            </div>

            <DrawerFooter className="border-t pb-[calc(env(safe-area-inset-bottom)+1rem)]">
              <Button variant="outline" className="min-h-11 w-full" onClick={() => setView("all")}>
                All Libraries
              </Button>
            </DrawerFooter>
          </>
        ) : (
          <>
            <DrawerHeader className="border-b text-left">
              <div className="flex items-center gap-2">
                {pins.length > 0 ? (
                  <Button
                    type="button"
                    variant="ghost"
                    size="icon-sm"
                    onClick={() => setView("favorites")}
                    aria-label="Back to Pinned Libraries"
                  >
                    <ArrowLeft className="size-4" />
                  </Button>
                ) : null}
                <div>
                  <DrawerTitle>All Libraries</DrawerTitle>
                  <DrawerDescription>Browse and pin libraries on every server.</DrawerDescription>
                </div>
              </div>
            </DrawerHeader>

            <div className="flex-1 overflow-y-auto px-2 py-2 pb-[calc(env(safe-area-inset-bottom)+1rem)]">
              <AllLibraries
                groups={groups}
                onOpenServerSection={openServerSection}
                onOpenLiveTv={(machineIdentifier) => {
                  handleOpenChange(false);
                  onOpenLiveTv(machineIdentifier);
                }}
                onRetryServer={onRetryServer}
                {...actions}
              />
            </div>
          </>
        )}
      </DrawerPopup>
    </Drawer>
  );
}

/** Every server's libraries, grouped under the server's name. */
export function AllLibraries({
  groups,
  onOpenLiveTv,
  onRetryServer,
  ...actions
}: Omit<LibraryPickerProps, "pins">) {
  return groups.map((group) => {
    const { server, content } = group;
    return (
      <section
        key={server.machineIdentifier}
        aria-label={server.name}
        aria-busy={content.kind === "Loading" ? true : undefined}
        className="pb-2"
      >
        <div className="text-muted-foreground flex min-h-9 items-center gap-2 px-3 text-xs font-medium">
          <h3 className="truncate">{server.name}</h3>
          {content.kind === "Loading" ? (
            <Spinner className="size-3" aria-label={`Loading ${server.name} libraries`} />
          ) : null}
          {content.kind === "Failed" ? (
            <>
              <TriangleAlert className="size-3.5 shrink-0" aria-hidden="true" />
              <span className="sr-only">Server offline</span>
              <span className="ml-auto">
                <RetryServerButton
                  serverName={server.name}
                  retrying={content.retrying}
                  onRetry={() => onRetryServer(server.machineIdentifier)}
                />
              </span>
            </>
          ) : null}
        </div>
        {content.kind === "Loading" ? (
          <div className="flex items-center gap-3 px-3 py-3">
            <Skeleton className="size-4 rounded" />
            <Skeleton className="h-4 w-1/2" />
          </div>
        ) : content.kind === "Failed" ? (
          <p className="text-muted-foreground px-3 pb-2 text-xs">{content.message}</p>
        ) : content.rows.length === 0 && !content.liveTv ? (
          <p className="text-muted-foreground px-3 pb-2 text-xs">No libraries found</p>
        ) : (
          <ul className="flex flex-col">
            {content.rows.map((row) => (
              <DrawerLibraryItem key={rowKey(row)} row={row} {...actions} />
            ))}
            {content.liveTv ? (
              <li>
                <a
                  href={liveTvHref(server.machineIdentifier)}
                  onClick={(event) =>
                    InAppLink.follow(event, () => onOpenLiveTv(server.machineIdentifier))
                  }
                  className={rowClass(isLiveTvOpen(group, actions.current))}
                >
                  <Radio className="text-muted-foreground size-4 shrink-0" />
                  <span className="truncate">Live TV</span>
                </a>
              </li>
            ) : null}
          </ul>
        )}
      </section>
    );
  });
}

function DrawerLibraryItem({
  row,
  showServer = false,
  current,
  pinning,
  onOpenServerSection,
  onTogglePin,
}: LibraryRowActions & { readonly row: LibraryRow; readonly showServer?: boolean }) {
  const { source, title, pinned } = row;
  const Icon = libraryIcon(row.kind);
  const open = () => onOpenServerSection(source.machineIdentifier, source.directoryID);
  return (
    <li className="flex items-center gap-1">
      <a
        href={libraryHref(row)}
        onClick={(event) => InAppLink.follow(event, open)}
        className={rowClass(isCurrentRow(row, current))}
      >
        <Icon className="text-muted-foreground size-4 shrink-0" />
        <span className="grid min-w-0 flex-1 leading-tight">
          <span className="truncate">{title}</span>
          {showServer ? (
            <span className="text-muted-foreground truncate text-xs">{row.serverName}</span>
          ) : null}
        </span>
      </a>
      <Button
        type="button"
        variant="ghost"
        size="icon"
        loading={pinning !== null && SidebarPins.same(pinning, source)}
        disabled={pinning !== null}
        aria-label={pinned ? `Unpin ${title}` : `Pin ${title}`}
        onClick={() => onTogglePin(source, pinned)}
        className={cn("shrink-0", pinned ? "text-primary" : "text-muted-foreground")}
      >
        {pinned ? <PinOff className="size-4" /> : <Pin className="size-4" />}
      </Button>
    </li>
  );
}

export interface LibraryHeaderProps {
  /** Unknown until the server has answered. */
  readonly title: string | undefined;
  readonly serverName: string | undefined;
  readonly picker: LibraryPickerProps;
  /** What is under way, such as opening a library on another server. */
  readonly status?: string | null;
  /** Where else to go from here. */
  readonly places: Places;
  /** Its tabs, which stay when the rest of this scrolls away. */
  readonly tabs: ReactNode;
}

/** The top of a library on a phone. Its name opens the other libraries. */
export function LibraryHeader({
  title,
  serverName,
  picker,
  status,
  places,
  tabs,
}: LibraryHeaderProps) {
  const [open, setOpen] = useState(false);

  return (
    <>
      <div className="flex shrink-0 items-start justify-between gap-2 px-4 pt-3 pb-1">
        {title === undefined ? (
          <div className="flex flex-col">
            <Skeleton className="my-0.5 h-8 w-44" />
            <Skeleton className="my-0.75 h-3.5 w-24" />
          </div>
        ) : (
          <button
            type="button"
            onClick={() => setOpen(true)}
            aria-label={`Switch library, currently ${title} on ${serverName}`}
            aria-haspopup="dialog"
            aria-expanded={open}
            className="focus-visible:ring-ring flex min-w-0 flex-col rounded-md text-left outline-none focus-visible:ring-2"
          >
            <span className="flex max-w-full items-center gap-3">
              <span className="truncate text-3xl leading-9 font-bold tracking-tight">{title}</span>
              <span className="bg-muted flex size-7 shrink-0 items-center justify-center rounded-full">
                {status ? (
                  <Spinner className="size-4" aria-label={status} />
                ) : (
                  <ChevronDown aria-hidden="true" className="size-4" />
                )}
              </span>
            </span>
            <span className="text-muted-foreground max-w-full truncate text-sm">{serverName}</span>
          </button>
        )}
        <HeaderPlaces {...places} />
      </div>
      {tabs === undefined ? null : (
        <div className="library-tabs surface-grain frost after:bg-border sticky top-0 z-30 shrink-0 bg-(--toolbar-background) after:absolute after:inset-x-0 after:bottom-0 after:h-px">
          {tabs}
        </div>
      )}

      <LibraryPickerDrawer open={open} onOpenChange={setOpen} {...picker} />
    </>
  );
}
