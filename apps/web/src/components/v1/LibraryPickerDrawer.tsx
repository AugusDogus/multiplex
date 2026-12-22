import { ArrowLeft, ChevronDown, Pin, PinOff, Radio, TriangleAlert } from "lucide-react";
import { useState } from "react";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import type { LibraryRow, ServerGroup } from "~/app/serverLibraries";
import type { VerifiedServer } from "~/client/discovery";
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
import { libraryIcon } from "./libraryIcon";
import { isCurrentRow, type LibraryRowActions, RetryServerButton, rowKey } from "./SidebarAll";

type View = "favorites" | "all";

export interface LibraryPickerProps extends LibraryRowActions {
  /** Every discovered server with its libraries. */
  readonly groups: readonly ServerGroup[];
  /** Pinned libraries on any server, in Plex order. */
  readonly pins: readonly LibraryRow[];
  readonly onOpenLiveTv: () => void;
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
      <DrawerPopup className="max-h-[85vh]" showBar>
        {view === "favorites" && pins.length > 0 ? (
          <>
            <DrawerHeader className="border-b text-left">
              <DrawerTitle>Favorite Libraries</DrawerTitle>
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
                    aria-label="Back to Favorite Libraries"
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
                onOpenLiveTv={() => {
                  handleOpenChange(false);
                  onOpenLiveTv();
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
  return groups.map(({ server, content }) => (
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
                href={Route.format({ kind: "Library", media: "liveTv" })}
                onClick={(event) => InAppLink.follow(event, onOpenLiveTv)}
                className={rowClass(
                  actions.current.kind === "Library" && actions.current.media === "liveTv",
                )}
              >
                <Radio className="text-muted-foreground size-4 shrink-0" />
                <span className="truncate">Live TV</span>
              </a>
            </li>
          ) : null}
        </ul>
      )}
    </section>
  ));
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
  const className = rowClass(isCurrentRow(row, current));
  const content = (
    <>
      <Icon className="text-muted-foreground size-4 shrink-0" />
      <span className="grid min-w-0 flex-1 leading-tight">
        <span className="truncate">{title}</span>
        {showServer ? (
          <span className="text-muted-foreground truncate text-xs">{row.serverName}</span>
        ) : null}
      </span>
    </>
  );
  return (
    <li className="flex items-center gap-1">
      {row.active ? (
        <a
          href={Route.format({ kind: "Section", sectionKey: source.directoryID })}
          onClick={(event) => InAppLink.follow(event, open)}
          className={className}
        >
          {content}
        </a>
      ) : (
        <button type="button" onClick={open} className={className}>
          {content}
        </button>
      )}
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

export interface LibraryHeaderDropdownProps extends LibraryPickerProps {
  readonly libraryTitle: string;
  readonly server: VerifiedServer;
}

export function LibraryHeaderDropdown({
  libraryTitle,
  server,
  ...picker
}: LibraryHeaderDropdownProps) {
  const [open, setOpen] = useState(false);

  return (
    <>
      <button
        type="button"
        onClick={() => setOpen(true)}
        aria-label={`Switch library, currently ${libraryTitle} on ${server.name}`}
        aria-haspopup="dialog"
        aria-expanded={open}
        className="text-foreground active:bg-accent/60 -mx-1.5 flex max-w-full min-w-0 items-center gap-1.5 rounded-md px-1.5 py-1 text-left"
      >
        <div className="flex min-w-0 flex-col leading-tight">
          <span className="truncate text-base font-semibold tracking-tight">{libraryTitle}</span>
          <span className="text-muted-foreground truncate text-xs">{server.name}</span>
        </div>
        <ChevronDown className="text-muted-foreground size-4 shrink-0" />
      </button>

      <LibraryPickerDrawer open={open} onOpenChange={setOpen} {...picker} />
    </>
  );
}
