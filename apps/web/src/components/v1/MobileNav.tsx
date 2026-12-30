import {
  Check,
  Home,
  Library as LibraryIcon,
  LogOut,
  Search,
  Server,
  Settings,
} from "lucide-react";
import { useState } from "react";
import { InAppLink } from "~/app/inAppLink";
import { Profiles } from "~/app/People";
import { type Destination, Route } from "~/app/router";
import type { Session } from "~/client/auth";
import type { VerifiedServer } from "~/client/discovery";
import type { HomeUser } from "~/client/home";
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
import { Account, type AccountLink } from "./account";
import type { Problem } from "~/client/problem";
import { LibraryPickerDrawer, type LibraryPickerProps } from "./LibraryPickerDrawer";

export interface MobileNavProps extends LibraryPickerProps {
  readonly session: Session;
  /** Home's. */
  readonly server: VerifiedServer;
  readonly servers: readonly VerifiedServer[];
  /** The library last open, on its tab and with its filters. */
  readonly lastLibrary: ServerLibrary | undefined;
  readonly onOpenLibrary: (library: ServerLibrary) => void;
  /** The Plex Home's profiles; empty outside a Home. */
  readonly homeUsers: readonly HomeUser[];
  readonly onSwitchProfile: (user: HomeUser, pin?: string) => Promise<Problem | undefined>;
  readonly onNavigate: (destination: Destination) => void;
  readonly onSearch: () => void;
  readonly onSettings: () => void;
  readonly onSwitchServer: (machineIdentifier: string) => void;
  readonly onSignOut: () => void;
}

type SectionRoute = Extract<Route, { readonly kind: "Section" }>;
type ServerLibrary = SectionRoute & { readonly server: string };
type NavOverlay = "libraries" | "you";

export function MobileNav({
  session,
  server,
  servers,
  lastLibrary,
  onOpenLibrary,
  homeUsers,
  onSwitchProfile,
  onNavigate,
  onSearch,
  onSettings,
  onSwitchServer,
  onSignOut,
  ...picker
}: MobileNavProps) {
  const { current, pins } = picker;
  const [overlay, setOverlay] = useState<NavOverlay | null>(null);
  const { user } = session;
  const avatarUrl = Account.avatar(user);
  const initials = Account.initials(user.title);

  const isHome = overlay === null && current.kind === "Home";
  const isLibrary =
    overlay === "libraries" ||
    (overlay === null && (current.kind === "Library" || current.kind === "Section"));
  const isYou = overlay === "you";

  // Back to the library last open, else the first pin on Home's server; one elsewhere can take a
  // while to open, so without either the picker opens.
  const firstPin = pins.find((row) => row.source.machineIdentifier === server.machineIdentifier);
  const library: ServerLibrary | undefined =
    lastLibrary ??
    (firstPin && {
      kind: "Section",
      sectionKey: firstPin.source.directoryID,
      server: firstPin.source.machineIdentifier,
    });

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
        {library !== undefined ? (
          <MobileTabLink
            label="Library"
            href={Route.format(library)}
            active={isLibrary}
            icon={LibraryIcon}
            onClick={() => {
              setOverlay(null);
              onOpenLibrary(library);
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
            <span>Library</span>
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
          <Avatar className={cn("size-5", isYou && "ring-foreground ring-1 ring-offset-1")}>
            {avatarUrl ? <AvatarImage src={avatarUrl} alt={user.title} /> : null}
            <AvatarFallback className="text-[10px]">{initials}</AvatarFallback>
          </Avatar>
          <span>You</span>
        </button>
      </nav>

      <LibraryPickerDrawer
        open={overlay === "libraries"}
        onOpenChange={(open) => setOverlay(open ? "libraries" : null)}
        {...picker}
      />

      <Drawer open={overlay === "you"} onOpenChange={(open) => setOverlay(open ? "you" : null)}>
        <DrawerPopup className="max-h-[85vh]" showBar>
          <DrawerHeader className="sr-only">
            <DrawerTitle>Your account</DrawerTitle>
            <DrawerDescription>Manage your account, subscription, and sign out.</DrawerDescription>
          </DrawerHeader>
          <div className="flex flex-col gap-1 overflow-y-auto px-3 pb-[calc(env(safe-area-inset-bottom)+1rem)]">
            <div className="flex items-center gap-3 px-2 pt-2 pb-4">
              <Avatar className="size-12">
                {avatarUrl ? <AvatarImage src={avatarUrl} alt={user.title} /> : null}
                <AvatarFallback>{initials}</AvatarFallback>
              </Avatar>
              <div className="grid min-w-0 flex-1 leading-tight">
                <span className="truncate text-base font-semibold">{user.title}</span>
                <span className="text-muted-foreground truncate text-sm">
                  {Account.detail(user)}
                </span>
              </div>
            </div>

            <YouLink {...Account.subscription(user)} />
            <Divider />

            {homeUsers.length > 1 ? (
              <>
                <div className="px-2 py-2">
                  <Profiles users={homeUsers} currentId={user.id} onSwitch={onSwitchProfile} />
                </div>
                <Divider />
              </>
            ) : null}

            {servers.length > 1 ? (
              <>
                {servers.map((entry) => {
                  const active = entry.machineIdentifier === server.machineIdentifier;
                  return (
                    <button
                      key={entry.machineIdentifier}
                      type="button"
                      aria-pressed={active}
                      onClick={() => {
                        setOverlay(null);
                        onSwitchServer(entry.machineIdentifier);
                      }}
                      className={cn(youRow, active && "font-medium")}
                    >
                      <Server className="size-4 shrink-0" />
                      <span className="min-w-0 flex-1 truncate">{entry.name}</span>
                      {active ? <Check className="size-4 shrink-0" /> : null}
                    </button>
                  );
                })}
                <Divider />
              </>
            ) : null}

            <button
              type="button"
              onClick={() => {
                setOverlay(null);
                onSettings();
              }}
              className={youRow}
            >
              <Settings className="size-4" />
              Settings
            </button>
            {Account.links.map((link) => (
              <YouLink key={link.href} {...link} />
            ))}
            <Divider />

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
              Sign Out
            </Button>
          </div>
        </DrawerPopup>
      </Drawer>
    </>
  );
}

const youRow =
  "text-foreground active:bg-accent/60 flex items-center gap-3 rounded-md px-3 py-3 text-left text-sm";

const Divider = () => <div className="bg-border my-1 h-px shrink-0" />;

function YouLink({ label, href, icon: Icon }: AccountLink) {
  return (
    <a href={href} target="_blank" rel="noopener noreferrer" className={youRow}>
      <Icon className="size-4" />
      {label}
    </a>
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
