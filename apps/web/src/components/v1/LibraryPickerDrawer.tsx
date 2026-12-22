import {
  ArrowLeft,
  ChevronDown,
  Film,
  Image as PhotoIcon,
  Music,
  Pin,
  PinOff,
  Radio,
  TvMinimal,
} from "lucide-react";
import { useState } from "react";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import type { VerifiedServer } from "~/client/discovery";
import { type Channel, type Library, MediaKind } from "~/client/library";
import { Button } from "~/components/ui/button";
import {
  Drawer,
  DrawerDescription,
  DrawerFooter,
  DrawerHeader,
  DrawerPopup,
  DrawerTitle,
} from "~/components/ui/drawer";
import { cn } from "~/lib/utils";

type View = "favorites" | "all";

export interface LibraryPickerDrawerProps {
  readonly open: boolean;
  readonly onOpenChange: (open: boolean) => void;
  readonly server: VerifiedServer;
  readonly libraries: readonly Library[];
  readonly channels: readonly Channel[];
  readonly pinnedSectionKeys: readonly string[];
  readonly current: Route;
  readonly pinningKey: string | null;
  readonly initialView?: View;
  readonly onOpenSection: (sectionKey: string) => void;
  readonly onOpenLiveTv: () => void;
  readonly onTogglePin: (library: Library, isPinned: boolean) => void;
}

function libraryIcon(kind: MediaKind) {
  switch (kind) {
    case "movies":
      return Film;
    case "tv":
      return TvMinimal;
    case "music":
      return Music;
    case "photos":
      return PhotoIcon;
    case "liveTv":
      return Radio;
  }
}

export function LibraryPickerDrawer({
  open,
  onOpenChange,
  server,
  libraries,
  channels,
  pinnedSectionKeys,
  current,
  pinningKey,
  initialView = "favorites",
  onOpenSection,
  onOpenLiveTv,
  onTogglePin,
}: LibraryPickerDrawerProps) {
  const [view, setView] = useState<View>(initialView);
  const pinnedSet = new Set(pinnedSectionKeys);
  const pinnedLibraries = pinnedSectionKeys
    .map((key) => libraries.find((lib) => lib.section.key === key))
    .filter((lib): lib is Library => lib !== undefined);

  function handleOpenChange(nextOpen: boolean) {
    if (!nextOpen) setView(initialView);
    onOpenChange(nextOpen);
  }

  function selectSection(sectionKey: string) {
    handleOpenChange(false);
    onOpenSection(sectionKey);
  }

  function selectLiveTv() {
    handleOpenChange(false);
    onOpenLiveTv();
  }

  const effectiveView = view === "favorites" && pinnedLibraries.length === 0 ? "all" : view;

  return (
    <Drawer open={open} onOpenChange={handleOpenChange}>
      <DrawerPopup className="max-h-[85vh]" showBar>
        {effectiveView === "favorites" ? (
          <>
            <DrawerHeader className="border-b text-left">
              <DrawerTitle>Favorite Libraries</DrawerTitle>
              <DrawerDescription>
                Quick access to the libraries you&apos;ve pinned.
              </DrawerDescription>
            </DrawerHeader>

            <div className="flex-1 overflow-y-auto px-2 py-2">
              <ul className="flex flex-col">
                {pinnedLibraries.map((lib) => {
                  const Icon = libraryIcon(lib.kind);
                  const active =
                    current.kind === "Section" && current.sectionKey === lib.section.key;
                  const title = lib.section.title || MediaKind.label(lib.kind);
                  return (
                    <li key={lib.section.key} className="flex items-center gap-1">
                      <a
                        href={Route.format({ kind: "Section", sectionKey: lib.section.key })}
                        onClick={(event) =>
                          InAppLink.follow(event, () => selectSection(lib.section.key))
                        }
                        className={cn(
                          "active:bg-accent/60 flex min-w-0 flex-1 items-center gap-3 rounded-lg px-3 py-3 text-sm",
                          active ? "bg-accent text-foreground font-semibold" : "text-foreground",
                        )}
                      >
                        <Icon className="text-muted-foreground size-4 shrink-0" />
                        <div className="grid min-w-0 flex-1 leading-tight">
                          <span className="truncate">{title}</span>
                          <span className="text-muted-foreground truncate text-xs">
                            {server.name}
                          </span>
                        </div>
                      </a>
                      <Button
                        type="button"
                        variant="ghost"
                        size="icon"
                        loading={pinningKey === lib.section.key}
                        aria-label={`Unpin ${title}`}
                        onClick={() => onTogglePin(lib, true)}
                        className="text-muted-foreground shrink-0"
                      >
                        <PinOff className="size-4" />
                      </Button>
                    </li>
                  );
                })}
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
                {pinnedLibraries.length > 0 ? (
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
                  <DrawerDescription>{server.name}</DrawerDescription>
                </div>
              </div>
            </DrawerHeader>

            <div className="flex-1 overflow-y-auto px-2 py-2 pb-[calc(env(safe-area-inset-bottom)+1rem)]">
              <ul className="flex flex-col">
                {libraries.map((lib) => {
                  const Icon = libraryIcon(lib.kind);
                  const isPinned = pinnedSet.has(lib.section.key);
                  const active =
                    current.kind === "Section" && current.sectionKey === lib.section.key;
                  const title = lib.section.title || MediaKind.label(lib.kind);
                  return (
                    <li key={lib.section.key} className="flex items-center gap-1">
                      <a
                        href={Route.format({ kind: "Section", sectionKey: lib.section.key })}
                        onClick={(event) =>
                          InAppLink.follow(event, () => selectSection(lib.section.key))
                        }
                        className={cn(
                          "active:bg-accent/60 flex min-w-0 flex-1 items-center gap-3 rounded-lg px-3 py-3 text-sm",
                          active ? "bg-accent text-foreground font-semibold" : "text-foreground",
                        )}
                      >
                        <Icon className="text-muted-foreground size-4 shrink-0" />
                        <span className="truncate">{title}</span>
                      </a>
                      <Button
                        type="button"
                        variant="ghost"
                        size="icon"
                        loading={pinningKey === lib.section.key}
                        aria-label={isPinned ? `Unpin ${title}` : `Pin ${title}`}
                        onClick={() => onTogglePin(lib, isPinned)}
                        className={cn(
                          "shrink-0",
                          isPinned ? "text-primary" : "text-muted-foreground",
                        )}
                      >
                        {isPinned ? <PinOff className="size-4" /> : <Pin className="size-4" />}
                      </Button>
                    </li>
                  );
                })}
                {channels.length > 0 ? (
                  <li>
                    <a
                      href={Route.format({ kind: "Library", media: "liveTv" })}
                      onClick={(event) => InAppLink.follow(event, selectLiveTv)}
                      className={cn(
                        "active:bg-accent/60 flex min-w-0 items-center gap-3 rounded-lg px-3 py-3 text-sm",
                        current.kind === "Library" && current.media === "liveTv"
                          ? "bg-accent text-foreground font-semibold"
                          : "text-foreground",
                      )}
                    >
                      <Radio className="text-muted-foreground size-4 shrink-0" />
                      <span className="truncate">Live TV</span>
                    </a>
                  </li>
                ) : null}
              </ul>
            </div>
          </>
        )}
      </DrawerPopup>
    </Drawer>
  );
}

export interface LibraryHeaderDropdownProps {
  readonly libraryTitle: string;
  readonly server: VerifiedServer;
  readonly libraries: readonly Library[];
  readonly channels: readonly Channel[];
  readonly pinnedSectionKeys: readonly string[];
  readonly current: Route;
  readonly pinningKey: string | null;
  readonly onOpenSection: (sectionKey: string) => void;
  readonly onOpenLiveTv: () => void;
  readonly onTogglePin: (library: Library, isPinned: boolean) => void;
}

export function LibraryHeaderDropdown({
  libraryTitle,
  server,
  libraries,
  channels,
  pinnedSectionKeys,
  current,
  pinningKey,
  onOpenSection,
  onOpenLiveTv,
  onTogglePin,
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

      <LibraryPickerDrawer
        open={open}
        onOpenChange={setOpen}
        server={server}
        libraries={libraries}
        channels={channels}
        pinnedSectionKeys={pinnedSectionKeys}
        current={current}
        pinningKey={pinningKey}
        initialView="favorites"
        onOpenSection={onOpenSection}
        onOpenLiveTv={onOpenLiveTv}
        onTogglePin={onTogglePin}
      />
    </>
  );
}
