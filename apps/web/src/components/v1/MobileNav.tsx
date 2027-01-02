import { Home, Library as LibraryIcon, Search } from "lucide-react";
import { InAppLink } from "~/app/inAppLink";
import type { NavOverlay } from "~/app/page";
import type { Tab } from "~/app/tab";
import { type Destination, Route } from "~/app/router";
import { cn } from "~/lib/utils";
import { AccountDrawer, type AccountActions } from "./AccountDrawer";
import { AccountFace } from "./AccountFace";
import { LibraryPickerDrawer, type LibraryPickerProps } from "./LibraryPickerDrawer";

export interface MobileNavProps {
  readonly account: AccountActions & { readonly onSettings: () => void };
  /** The entry that the page on screen belongs to, if it is one of them. */
  readonly tab: Tab | undefined;
  readonly picker: LibraryPickerProps;
  readonly overlay: NavOverlay | null;
  readonly onOverlay: (overlay: NavOverlay | null) => void;
  /** The library last open, on its tab and with its filters. */
  readonly lastLibrary: ServerLibrary | undefined;
  readonly onOpenLibrary: (library: ServerLibrary) => void;
  readonly onNavigate: (destination: Destination) => void;
  /** Opens Search, or puts the cursor in its field when it is open. */
  readonly onSearch: () => void;
}

type SectionRoute = Extract<Route, { readonly kind: "Section" }>;
type ServerLibrary = SectionRoute & { readonly server: string };

export function MobileNav({
  account,
  tab,
  picker,
  overlay,
  onOverlay: setOverlay,
  lastLibrary,
  onOpenLibrary,
  onNavigate,
  onSearch,
}: MobileNavProps) {
  const { pins } = picker;
  const shown = overlay === null ? tab : overlay === "you" ? "You" : "Library";
  const isLibrary = shown === "Library";
  const isYou = shown === "You";

  // Back to the library last open, else the first pin. Without either the picker opens.
  const [firstPin] = pins;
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
          active={shown === "Home"}
          icon={Home}
          onClick={() => {
            setOverlay(null);
            onNavigate("Home");
          }}
        />
        {library !== undefined || account.session === undefined ? (
          <MobileTabLink
            label="Library"
            // The first one, as long as nobody knows which there are.
            href={Route.format(library ?? { kind: "Library", media: null })}
            active={isLibrary}
            icon={LibraryIcon}
            onClick={() => {
              setOverlay(null);
              if (library === undefined) onNavigate("Library");
              else onOpenLibrary(library);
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
        <MobileTabLink
          label="Search"
          href={Route.format({ kind: "Search" })}
          active={shown === "Search"}
          icon={Search}
          onClick={() => {
            setOverlay(null);
            onSearch();
          }}
        />
        <button
          type="button"
          aria-label="You"
          aria-current={isYou && overlay === null ? "page" : undefined}
          onClick={() => setOverlay("you")}
          className={cn(
            "flex flex-1 flex-col items-center justify-center gap-1 py-2.5 text-[11px] leading-none transition-colors",
            isYou ? "text-foreground font-semibold" : "text-muted-foreground font-medium",
          )}
        >
          <AccountFace
            session={account.session}
            name={account.userName}
            className={cn("size-5", isYou && "ring-foreground ring-1 ring-offset-1")}
            fallbackClassName="text-[10px]"
          />
          <span>You</span>
        </button>
      </nav>

      <LibraryPickerDrawer
        open={overlay === "libraries"}
        onOpenChange={(open) => setOverlay(open ? "libraries" : null)}
        {...picker}
      />

      <AccountDrawer
        {...account}
        open={overlay === "you"}
        onOpenChange={(open) => setOverlay(open ? "you" : null)}
      />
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
