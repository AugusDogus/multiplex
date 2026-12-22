import { Home, Library as LibraryIcon, LogOut, Palette, Search, Server, Users } from "lucide-react";
import { useState } from "react";
import type { Destination } from "~/app/Header";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import type { Session } from "~/client/auth";
import type { VerifiedServer } from "~/client/discovery";
import type { Channel, Library } from "~/client/library";
import { Avatar, AvatarFallback, AvatarImage } from "~/components/ui/avatar";
import { Button } from "~/components/ui/button";
import {
  Drawer,
  DrawerDescription,
  DrawerHeader,
  DrawerPopup,
  DrawerTitle,
} from "~/components/ui/drawer";
import { cn } from "~/lib/utils";
import { LibraryPickerDrawer } from "./LibraryPickerDrawer";

export interface MobileNavProps {
  readonly session: Session;
  readonly server: VerifiedServer;
  readonly servers: readonly VerifiedServer[];
  readonly libraries: readonly Library[];
  readonly channels: readonly Channel[];
  readonly pinnedSectionKeys: readonly string[];
  readonly current: Route;
  readonly pinningKey: string | null;
  readonly onNavigate: (destination: Destination) => void;
  readonly onOpenSection: (sectionKey: string) => void;
  readonly onOpenLiveTv: () => void;
  readonly onTogglePin: (library: Library, isPinned: boolean) => void;
  readonly onSearch: () => void;
  readonly onSettings: () => void;
  readonly onSwitchServer: (machineIdentifier: string) => void;
  readonly onSignOut: () => void;
}

type NavOverlay = "libraries" | "you";

function safeAvatarUrl(url: string | undefined): string | undefined {
  if (!url) return undefined;
  try {
    const parsed = new URL(url);
    return parsed.protocol === "https:" ? parsed.href : undefined;
  } catch {
    return undefined;
  }
}

export function MobileNav({
  session,
  server,
  servers,
  libraries,
  channels,
  pinnedSectionKeys,
  current,
  pinningKey,
  onNavigate,
  onOpenSection,
  onOpenLiveTv,
  onTogglePin,
  onSearch,
  onSettings,
  onSwitchServer,
  onSignOut,
}: MobileNavProps) {
  const [overlay, setOverlay] = useState<NavOverlay | null>(null);
  const avatarUrl = safeAvatarUrl(session.user.thumb);
  const initials =
    session.user.title
      .split(/\s+/)
      .filter(Boolean)
      .slice(0, 2)
      .map((part) => part[0]?.toUpperCase() ?? "")
      .join("") || "U";

  const isHome = overlay === null && current.kind === "Home";
  const isLibrary =
    overlay === "libraries" ||
    (overlay === null && (current.kind === "Library" || current.kind === "Section"));
  const isYou =
    overlay === "you" ||
    (overlay === null &&
      (current.kind === "Settings" || current.kind === "Rooms" || current.kind === "Room"));

  const firstPinnedKey = pinnedSectionKeys[0];

  return (
    <>
      <nav
        aria-label="Primary"
        className="frost fixed inset-x-0 bottom-0 z-40 flex border-t bg-(--dialog-surface) pb-[env(safe-area-inset-bottom)] md:hidden"
      >
        <MobileTabLink
          label="Home"
          href={Route.format(Route.home)}
          active={isHome}
          icon={Home}
          onClick={() => {
            setOverlay(null);
            onNavigate("Home");
          }}
        />
        {firstPinnedKey !== undefined &&
        current.kind !== "Library" &&
        current.kind !== "Section" ? (
          <MobileTabLink
            label="Libraries"
            href={Route.format({ kind: "Section", sectionKey: firstPinnedKey })}
            active={isLibrary}
            icon={LibraryIcon}
            onClick={() => {
              setOverlay(null);
              onOpenSection(firstPinnedKey);
            }}
          />
        ) : (
          <button
            type="button"
            aria-current={isLibrary ? "page" : undefined}
            onClick={() => setOverlay("libraries")}
            className={cn(
              "flex flex-1 flex-col items-center justify-center gap-1 py-2.5 text-[11px] leading-none transition-colors",
              isLibrary ? "text-foreground font-semibold" : "text-muted-foreground font-medium",
            )}
          >
            <LibraryIcon aria-hidden="true" className="size-5" />
            <span>Libraries</span>
          </button>
        )}
        <button
          type="button"
          onClick={() => {
            setOverlay(null);
            onSearch();
          }}
          className="text-muted-foreground flex flex-1 flex-col items-center justify-center gap-1 py-2.5 text-[11px] leading-none font-medium transition-colors"
        >
          <Search className="size-5" aria-hidden="true" />
          <span>Search</span>
        </button>
        <button
          type="button"
          onClick={() => setOverlay("you")}
          className={cn(
            "flex flex-1 flex-col items-center justify-center gap-1 py-2.5 text-[11px] leading-none transition-colors",
            isYou ? "text-foreground font-semibold" : "text-muted-foreground font-medium",
          )}
        >
          <Avatar className={cn("size-6", isYou && "ring-foreground ring-1 ring-offset-1")}>
            {avatarUrl ? <AvatarImage src={avatarUrl} alt={session.user.title} /> : null}
            <AvatarFallback className="text-[10px]">{initials}</AvatarFallback>
          </Avatar>
          <span>You</span>
        </button>
      </nav>

      <LibraryPickerDrawer
        open={overlay === "libraries"}
        onOpenChange={(open) => setOverlay(open ? "libraries" : null)}
        server={server}
        libraries={libraries}
        channels={channels}
        pinnedSectionKeys={pinnedSectionKeys}
        current={current}
        pinningKey={pinningKey}
        initialView={pinnedSectionKeys.length > 0 ? "favorites" : "all"}
        onOpenSection={onOpenSection}
        onOpenLiveTv={onOpenLiveTv}
        onTogglePin={onTogglePin}
      />

      <Drawer open={overlay === "you"} onOpenChange={(open) => setOverlay(open ? "you" : null)}>
        <DrawerPopup className="max-h-[85vh]" showBar>
          <DrawerHeader className="sr-only">
            <DrawerTitle>Your account</DrawerTitle>
            <DrawerDescription>
              Manage Watch Together rooms, server, appearance, and sign out.
            </DrawerDescription>
          </DrawerHeader>
          <div className="flex flex-col gap-1 px-3 pb-[calc(env(safe-area-inset-bottom)+1rem)]">
            <div className="flex items-center gap-3 px-2 pt-2 pb-4">
              <Avatar className="size-12">
                {avatarUrl ? <AvatarImage src={avatarUrl} alt={session.user.title} /> : null}
                <AvatarFallback>{initials}</AvatarFallback>
              </Avatar>
              <div className="grid min-w-0 flex-1 leading-tight">
                <span className="truncate text-base font-semibold">{session.user.title}</span>
                <span className="text-muted-foreground truncate text-sm">{server.name}</span>
              </div>
            </div>

            <button
              type="button"
              onClick={() => {
                setOverlay(null);
                onNavigate("Rooms");
              }}
              className="text-foreground active:bg-accent/60 flex items-center gap-3 rounded-md px-3 py-3 text-left text-sm"
            >
              <Users className="size-4" />
              Watch Together
            </button>

            <button
              type="button"
              onClick={() => {
                setOverlay(null);
                onSettings();
              }}
              className="text-foreground active:bg-accent/60 flex items-center gap-3 rounded-md px-3 py-3 text-left text-sm"
            >
              <Palette className="size-4" />
              Appearance &amp; Settings
            </button>

            {servers.length > 1 ? (
              <>
                <div className="bg-border my-1 h-px" />
                <div className="flex flex-col gap-1">
                  {servers.map((entry) => (
                    <button
                      key={entry.machineIdentifier}
                      type="button"
                      onClick={() => {
                        setOverlay(null);
                        onSwitchServer(entry.machineIdentifier);
                      }}
                      className={cn(
                        "active:bg-accent/60 flex items-center gap-3 rounded-md px-3 py-2.5 text-left text-sm",
                        entry.machineIdentifier === server.machineIdentifier
                          ? "bg-accent font-medium"
                          : "text-foreground",
                      )}
                    >
                      <Server className="size-4" />
                      <span className="truncate">{entry.name}</span>
                    </button>
                  ))}
                </div>
              </>
            ) : null}

            <div className="bg-border my-1 h-px" />

            <Button
              type="button"
              variant="ghost"
              onClick={() => {
                setOverlay(null);
                onSignOut();
              }}
              className="justify-start gap-3 px-3 py-3 text-sm"
            >
              <LogOut className="size-4" />
              Log out
            </Button>
          </div>
        </DrawerPopup>
      </Drawer>
    </>
  );
}

function MobileTabLink({
  label,
  href,
  active,
  icon: Icon,
  onClick,
}: {
  readonly label: string;
  readonly href: string;
  readonly active: boolean;
  readonly icon: typeof Home;
  readonly onClick: () => void;
}) {
  return (
    <a
      href={href}
      aria-current={active ? "page" : undefined}
      onClick={(event) => InAppLink.follow(event, onClick)}
      className={cn(
        "flex flex-1 flex-col items-center justify-center gap-1 py-2.5 text-[11px] leading-none transition-colors",
        active ? "text-foreground font-semibold" : "text-muted-foreground font-medium",
      )}
    >
      <Icon aria-hidden="true" className="size-5" />
      <span>{label}</span>
    </a>
  );
}
