import { Skelly } from "use-skelly/react";
import { useEffect, useId, useRef, useState } from "react";
import type { Session } from "../client/auth";
import type { VerifiedServer } from "../client/discovery";
import { Avatar } from "../client/home";
import { MultiplexLogo, PlayerIcon } from "../components/ui";
import { Keys, paletteKeys } from "./CommandPalette";
import { InAppLink } from "./inAppLink";
import { Spinner } from "./Loading";
import { Route } from "./router";

/** The three top-level destinations, the same on iOS, Android and Desktop. */
export type Destination = "Home" | "Library" | "Rooms";

/** A library section the account pinned in Plex, on the server being browsed. */
export type PinnedTab = { readonly sectionKey: string; readonly title: string };

/** The page the header marks current: a destination, or one library section. */
export type NavCurrent =
  | { readonly kind: "Destination"; readonly destination: Destination }
  | { readonly kind: "Section"; readonly sectionKey: string };

/** One link in the nav pill. */
type NavItem =
  | { readonly kind: "Destination"; readonly destination: Destination }
  | { readonly kind: "Pinned"; readonly tab: PinnedTab };

export const NavItems = {
  /** `Home`, the pinned libraries in the account's order, then `Library` and `Rooms`. */
  of: (pinned: readonly PinnedTab[]): readonly NavItem[] => [
    { kind: "Destination", destination: "Home" },
    ...pinned.map((tab): NavItem => ({ kind: "Pinned", tab })),
    { kind: "Destination", destination: "Library" },
    { kind: "Destination", destination: "Rooms" },
  ],

  /** A pinned tab is current on its own section; Library on any other library page. */
  isCurrent: (item: NavItem, current: NavCurrent, pinned: readonly PinnedTab[]) => {
    if (item.kind === "Pinned")
      return current.kind === "Section" && current.sectionKey === item.tab.sectionKey;
    if (current.kind === "Destination") return current.destination === item.destination;
    return (
      item.destination === "Library" && !pinned.some((p) => p.sectionKey === current.sectionKey)
    );
  },
} as const;

const destinationRoute = (destination: Destination): Route => {
  switch (destination) {
    case "Home":
      return Route.home;
    case "Library":
      return { kind: "Library", media: null };
    case "Rooms":
      return { kind: "Rooms" };
  }
};

/**
 * `Clear` floats over a full-bleed hero (the hero carries its own top scrim); `Glass` is the
 * frosted bar used once the page scrolls and on every page without a hero.
 */
export type HeaderSurface = "Clear" | "Glass";

export const HeaderSurface = {
  of: (overHero: boolean, scrolled: boolean): HeaderSurface =>
    overHero && !scrolled ? "Clear" : "Glass",
} as const;

const scrolledNow = () => typeof window !== "undefined" && window.scrollY > 0;

/** Whether the page has scrolled at all; the header turns to glass as soon as it does. */
function useScrolled() {
  const [scrolled, setScrolled] = useState(scrolledNow);
  useEffect(() => {
    const listener = () => setScrolled(scrolledNow());
    listener();
    window.addEventListener("scroll", listener, { passive: true });
    return () => window.removeEventListener("scroll", listener);
  }, []);
  return scrolled;
}

export const connectionLabel = (server: VerifiedServer) =>
  server.local ? "local" : server.relay ? "relay" : "remote";

export type HeaderProps = {
  readonly current: NavCurrent;
  /** Pinned libraries that exist on `server`, in the account's pin order. */
  readonly pinned: readonly PinnedTab[];
  /** The page starts with a full-bleed hero the header floats over. */
  readonly overHero: boolean;
  /** Short progress label for the header spinner, announced politely to screen readers. */
  readonly status: string | null;
  readonly session: Session;
  readonly servers: readonly VerifiedServer[];
  readonly server: VerifiedServer;
  readonly onNavigate: (destination: Destination) => void;
  readonly onOpenSection: (sectionKey: string) => void;
  readonly onSearch: () => void;
  readonly onSwitchServer: (machineIdentifier: string) => void;
  readonly onSettings: () => void;
  readonly onSignOut: () => void;
};

/**
 * Floating app header: wordmark left, a glass pill of the destinations (with the account's
 * pinned libraries after Home) centred, and Search plus one account/server pill on the right.
 */
export function Header(props: HeaderProps) {
  const scrolled = useScrolled();
  return (
    <header className="web-header" data-surface={HeaderSurface.of(props.overHero, scrolled)}>
      <div className="web-header__start">
        <a
          className="web-brand"
          href={Route.format(Route.home)}
          aria-label="Multiplex, Home"
          onClick={(event) => InAppLink.follow(event, () => props.onNavigate("Home"))}
        >
          <MultiplexLogo />
          <span className="web-brand__word">Multiplex</span>
        </a>
        {props.status ? (
          <span className="web-header__status">
            <Spinner label={props.status} />
          </span>
        ) : null}
      </div>
      <Skelly
        name="multiplex-header-nav"
        className="web-header__center-slot"
        loading={false}
        visual="shimmer"
      >
        <nav className="web-nav" aria-label="Primary">
          {NavItems.of(props.pinned).map((item) => (
            <a
              key={item.kind === "Pinned" ? `section-${item.tab.sectionKey}` : item.destination}
              className="web-nav__item"
              href={Route.format(
                item.kind === "Pinned"
                  ? { kind: "Section", sectionKey: item.tab.sectionKey }
                  : destinationRoute(item.destination),
              )}
              aria-current={
                NavItems.isCurrent(item, props.current, props.pinned) ? "page" : undefined
              }
              onClick={(event) =>
                InAppLink.follow(event, () =>
                  item.kind === "Pinned"
                    ? props.onOpenSection(item.tab.sectionKey)
                    : props.onNavigate(item.destination),
                )
              }
            >
              {item.kind === "Pinned" ? item.tab.title : item.destination}
            </a>
          ))}
        </nav>
        <div className="web-header__end">
          <button
            type="button"
            className="web-search-trigger"
            aria-label="Search or jump to"
            aria-keyshortcuts="Meta+K Control+K /"
            onClick={props.onSearch}
          >
            <PlayerIcon name="search" small />
            <span className="web-search-trigger__label">Search</span>
            <Keys keys={paletteKeys} />
          </button>
          <AccountMenu {...props} />
        </div>
      </Skelly>
    </header>
  );
}

function AccountAvatar(props: { readonly session: Session }) {
  const { user } = props.session;
  const thumb = Avatar.httpsOnly(user.thumb);
  return thumb ? (
    <img className="web-avatar" src={thumb} alt="" decoding="async" />
  ) : (
    <span className="web-avatar" aria-hidden="true">
      {user.title.slice(0, 1).toUpperCase()}
    </span>
  );
}

/** One pill naming the server; it opens the server switcher, account details and sign out. */
function AccountMenu(props: HeaderProps) {
  const id = useId();
  const menu = useRef<HTMLDivElement>(null);
  const [open, setOpen] = useState(false);
  const { session, server, servers } = props;
  const then = (run: () => void) => () => {
    menu.current?.hidePopover();
    run();
  };
  return (
    <>
      <button
        type="button"
        className="web-account"
        popoverTarget={id}
        aria-haspopup="dialog"
        aria-expanded={open}
        aria-label={`${server.name}, signed in as ${session.user.title}`}
      >
        <AccountAvatar session={session} />
        <span className="web-account__server">{server.name}</span>
        <PlayerIcon name="chevronDown" small />
      </button>
      <div
        id={id}
        ref={menu}
        className="web-account-menu"
        popover="auto"
        role="dialog"
        aria-label="Account and server"
        onToggle={(event) => setOpen(event.newState === "open")}
      >
        <div className="web-account-menu__who">
          <AccountAvatar session={session} />
          <span>
            <strong>{session.user.title}</strong>
            <span className="web-muted">Signed in with Plex</span>
          </span>
        </div>
        <p className="web-account-menu__heading">Server</p>
        <ul className="web-account-menu__list">
          {servers.map((s) => {
            const current = s.machineIdentifier === server.machineIdentifier;
            return (
              <li key={s.machineIdentifier}>
                <button
                  type="button"
                  className="web-account-menu__item"
                  aria-pressed={current}
                  onClick={then(() => props.onSwitchServer(s.machineIdentifier))}
                >
                  <PlayerIcon name="server" small />
                  <span className="web-account-menu__label">
                    {s.name}
                    <span className="web-muted">{connectionLabel(s)}</span>
                  </span>
                  {current ? <PlayerIcon name="check" small /> : null}
                </button>
              </li>
            );
          })}
        </ul>
        <hr className="web-account-menu__rule" />
        <button type="button" className="web-account-menu__item" onClick={then(props.onSettings)}>
          <PlayerIcon name="settings" small />
          <span className="web-account-menu__label">Settings and profiles</span>
        </button>
        <button type="button" className="web-account-menu__item" onClick={then(props.onSignOut)}>
          <PlayerIcon name="user" small />
          <span className="web-account-menu__label">Sign out</span>
        </button>
      </div>
    </>
  );
}
