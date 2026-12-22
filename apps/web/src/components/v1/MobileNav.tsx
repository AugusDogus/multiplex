import { Home, Library as LibraryIcon, LogOut, Palette, Search, Server, Users } from "lucide-react";
import { useState } from "react";
import type { Destination } from "~/app/Header";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import type { Session } from "~/client/auth";
import type { VerifiedServer } from "~/client/discovery";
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

export interface MobileNavProps {
  readonly session: Session;
  readonly server: VerifiedServer;
  readonly servers: readonly VerifiedServer[];
  readonly current: Route;
  readonly onNavigate: (destination: Destination) => void;
  readonly onSearch: () => void;
  readonly onSettings: () => void;
  readonly onSwitchServer: (machineIdentifier: string) => void;
  readonly onSignOut: () => void;
}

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
  current,
  onNavigate,
  onSearch,
  onSettings,
  onSwitchServer,
  onSignOut,
}: MobileNavProps) {
  const [youOpen, setYouOpen] = useState(false);
  const avatarUrl = safeAvatarUrl(session.user.thumb);
  const initials =
    session.user.title
      .split(/\s+/)
      .filter(Boolean)
      .slice(0, 2)
      .map((part) => part[0]?.toUpperCase() ?? "")
      .join("") || "U";

  const isLibrary = current.kind === "Library" || current.kind === "Section";
  const isRooms = current.kind === "Rooms" || current.kind === "Room";

  return (
    <>
      <nav
        aria-label="Mobile navigation"
        className="frost fixed inset-x-0 bottom-0 z-40 flex items-center justify-around border-t border-(--glass-divider) bg-(--glass-sidebar) px-2 pt-2 pb-[calc(env(safe-area-inset-bottom)+0.5rem)] md:hidden"
      >
        <MobileNavLink
          label="Home"
          href={Route.format(Route.home)}
          active={current.kind === "Home"}
          icon={Home}
          onClick={() => onNavigate("Home")}
        />
        <MobileNavLink
          label="Library"
          href={Route.format({ kind: "Library", media: null })}
          active={isLibrary}
          icon={LibraryIcon}
          onClick={() => onNavigate("Library")}
        />
        <MobileNavLink
          label="Rooms"
          href={Route.format({ kind: "Rooms" })}
          active={isRooms}
          icon={Users}
          onClick={() => onNavigate("Rooms")}
        />
        <button
          type="button"
          onClick={onSearch}
          className="text-muted-foreground flex flex-1 flex-col items-center gap-1 py-1 text-[11px] font-medium"
        >
          <Search className="size-5" aria-hidden="true" />
          <span>Search</span>
        </button>
        <button
          type="button"
          onClick={() => setYouOpen(true)}
          className={cn(
            "flex flex-1 flex-col items-center gap-1 py-1 text-[11px] font-medium",
            current.kind === "Settings" ? "text-foreground" : "text-muted-foreground",
          )}
        >
          <Avatar className="size-5">
            {avatarUrl ? <AvatarImage src={avatarUrl} alt={session.user.title} /> : null}
            <AvatarFallback className="text-[10px]">{initials}</AvatarFallback>
          </Avatar>
          <span>You</span>
        </button>
      </nav>

      <Drawer open={youOpen} onOpenChange={setYouOpen}>
        <DrawerPopup className="max-h-[85vh]" showBar>
          <DrawerHeader className="sr-only">
            <DrawerTitle>Your account</DrawerTitle>
            <DrawerDescription>Manage server, appearance, and sign out.</DrawerDescription>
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

            {servers.length > 1 ? (
              <div className="mb-2 flex flex-col gap-1">
                {servers.map((entry) => (
                  <button
                    key={entry.machineIdentifier}
                    type="button"
                    onClick={() => {
                      setYouOpen(false);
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
            ) : null}

            <div className="bg-border my-1 h-px" />

            <button
              type="button"
              onClick={() => {
                setYouOpen(false);
                onSettings();
              }}
              className="text-foreground active:bg-accent/60 flex items-center gap-3 rounded-md px-3 py-3 text-left text-sm"
            >
              <Palette className="size-4" />
              Appearance & Settings
            </button>

            <div className="bg-border my-1 h-px" />

            <Button
              type="button"
              variant="ghost"
              onClick={() => {
                setYouOpen(false);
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

function MobileNavLink({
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
        "flex flex-1 flex-col items-center gap-1 py-1 text-[11px]",
        active ? "text-foreground font-semibold" : "text-muted-foreground font-medium",
      )}
    >
      <Icon
        aria-hidden="true"
        className={cn("size-5 transition-transform", active && "scale-110")}
      />
      <span>{label}</span>
    </a>
  );
}
