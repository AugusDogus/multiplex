import { ChevronRight } from "lucide-react";
import { Fragment, memo, type MouseEvent, type ReactNode, useEffect, useState } from "react";
import type { HomeHub, LibraryPivots } from "../client/browse";
import type { VerifiedServer } from "../client/discovery";
import { type Channel, Library, type MediaKind, type MediaItem } from "../client/library";
import type { PinnedSource } from "../client/pinnedSources";
import type { Room } from "../client/together";
import type { WatchlistEntry } from "../client/watchlist";
import { Begun, type BegunOn } from "./begun";
import { ContinueWatchingDrawer } from "../components/v1/ContinueWatchingDrawer";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard, type PosterCardShape } from "../components/v1/MediaPosterCard";
import type { TitleActions } from "../components/v1/TitleMenu";
import { InAppLink } from "./inAppLink";
import { itemPosterThumb } from "./itemPictures";
import { itemSubtitle } from "./itemWords";
import { hasEpisodes } from "./nextEpisode";
import { OfServer, type Servers } from "./OfServer";
import { usePosterActions } from "./posterActions";
import type { Route } from "./router";
import { useServerHref } from "./serverImages";
import { useSettledRows } from "./settledRows";
import { useWarm } from "./warm";

export type Catalog = {
  readonly server: VerifiedServer;
  readonly libraries: readonly Library[];
  readonly channels: readonly Channel[];
  readonly continueWatching: readonly MediaItem[];
  /** The server's own Home rows. */
  readonly hubs: readonly HomeHub[];
  /** The account's synced sidebar pins, across every server, in the account's order. */
  readonly pinned: readonly PinnedSource[];
  /** The tabs of each library. Unknown, a library shows all of them. */
  readonly pivots?: LibraryPivots | undefined;
  /**
   * Set until more of the server was read than its list of libraries. They hold no items yet, which
   * does not mean that they are empty.
   */
  readonly partial?: true | undefined;
  /** The account's watchlist, once plex.tv has said what is on it. */
  readonly watchlist?: readonly WatchlistEntry[] | undefined;
  /** The account's Watch Together rooms, as they were last read. */
  readonly rooms?: readonly Room[] | undefined;
  /** What was begun on the account's other servers when Home was last open. */
  readonly begunElsewhere?: readonly BegunOn[] | undefined;
};

/** What a server says of itself, without what the account keeps on plex.tv. */
export type ServerCatalog = Omit<Catalog, "pinned" | "watchlist" | "rooms" | "begunElsewhere">;

export type WatchlistState =
  | { readonly kind: "Unknown" }
  | { readonly kind: "Known"; readonly entries: readonly WatchlistEntry[] };

/** Which item types a kind's shelf shows; containers (seasons, albums) open from their parent. */
export const shelfTypes: Record<MediaKind, readonly string[]> = {
  movies: ["movie"],
  tv: ["show"],
  liveTv: ["channel"],
  music: ["artist", "album"],
  photos: ["photoalbum", "photo"],
};

function cardShape(item: MediaItem): PosterCardShape {
  switch (item.type) {
    case "channel":
      return "channel";
    case "artist":
    case "album":
    case "track":
      return "square";
    case "photo":
    case "photoalbum":
    // A home video lies among the photos.
    case "clip":
      return "photo";
    default:
      return "poster";
  }
}

function itemDisplayTitle(item: MediaItem): string {
  if (item.type === "episode" && item.grandparentTitle) return item.grandparentTitle;
  return item.title;
}

/** A show or season is watched from the episode it goes on with. */
export const canWatchTogether = (item: MediaItem) =>
  hasEpisodes(item) ||
  (Library.isPlayable(item) && ["movie", "episode", "clip"].includes(item.type));

/** What can be done with `item` from its card or its row, given what its page can do. */
export function useTitleActions(
  item: MediaItem,
  page: {
    readonly onPlay?: ((item: MediaItem) => void) | undefined;
    readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
    readonly onRemoveFromContinueWatching?: ((item: MediaItem) => void) | undefined;
  },
): TitleActions {
  const actions = usePosterActions();
  const { onPlay, onWatchTogether, onRemoveFromContinueWatching } = page;
  const watchlisted = actions?.isOnWatchlist(item);
  return {
    onRemoveFromContinueWatching:
      onRemoveFromContinueWatching && (() => onRemoveFromContinueWatching(item)),
    onPlay:
      onPlay && (Library.isPlayable(item) || hasEpisodes(item)) ? () => onPlay(item) : undefined,
    onWatchTogether:
      onWatchTogether && canWatchTogether(item) ? () => onWatchTogether(item) : undefined,
    onMarkWatched:
      actions && Library.markOffered(item) === "Watched"
        ? () => actions.onSetWatched(item, true)
        : undefined,
    onMarkUnwatched:
      actions && Library.markOffered(item) === "Unwatched"
        ? () => actions.onSetWatched(item, false)
        : undefined,
    onToggleWatchlist:
      actions && watchlisted !== undefined
        ? () => actions.onToggleWatchlist(item, !watchlisted)
        : undefined,
    onWatchlist: watchlisted,
    onAddToPlaylist: actions ? () => actions.onAddToPlaylist(item) : undefined,
    onGetInfo:
      actions && (Library.isPlayable(item) || item.type === "photo")
        ? () => actions.onGetInfo(item)
        : undefined,
    onQueue: actions?.canQueue(item) ? (end) => actions.onQueue(item, end) : undefined,
  };
}

/** Memoized, so a grid that grows by a page only draws the new page. */
export const ItemTile = memo(function ItemTile(props: {
  readonly item: MediaItem;
  readonly priority?: boolean;
  /** Lines to leave room for under its name, where every card has to be as tall. */
  readonly lines?: number | undefined;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay?: ((item: MediaItem) => void) | undefined;
  readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
  /** Set for a Continue Watching card. */
  readonly onRemoveFromContinueWatching?: ((item: MediaItem) => void) | undefined;
  readonly onNavigateClick?: ((event: MouseEvent) => void) | undefined;
}) {
  const { item } = props;
  const actions = useTitleActions(item, props);
  const hrefOf = useServerHref();
  const warm = useWarm();
  return (
    <MediaPosterCard
      {...actions}
      title={itemDisplayTitle(item)}
      subtitle={itemSubtitle(item)}
      thumb={itemPosterThumb(item)}
      shape={cardShape(item)}
      href={hrefOf({ kind: "Item", ratingKey: item.ratingKey })}
      progress={Library.progress(item)}
      watched={Library.isWatched(item)}
      priority={props.priority ?? false}
      lines={props.lines}
      onOpen={() => props.onSelect(item)}
      onRest={warm === undefined ? undefined : () => warm.item(item)}
      onNavigateClick={props.onNavigateClick}
    />
  );
});

export interface HomeProps {
  readonly catalog: Catalog;
  /** The row of Watch Together rooms, if there are any. */
  readonly rooms?: ReactNode;
  /** Continue Watching, of every server. */
  readonly begun: ReactNode;
  /** Whether Home is on screen, with nothing over it. */
  readonly isShown?: boolean;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
  readonly onOpenHub: (hub: HubPage) => void;
}

/**
 * The rows Home shows: the server's own, else (servers without `/hubs`) what each movie and show
 * library added last.
 */
export const homeRows = (catalog: Catalog): readonly HomeHub[] =>
  catalog.hubs.length > 0
    ? catalog.hubs
    : catalog.libraries.flatMap((library) => {
        if (library.kind !== "movies" && library.kind !== "tv") return [];
        const items = library.items.filter((i) => shelfTypes[library.kind].includes(i.type));
        const { key, title } = library.section;
        return items.length === 0
          ? []
          : [{ id: `section-${key}`, title: `Recently Added in ${title}`, items }];
      });

/** A touch screen has no pointer that could choose between a card and the Play button on it. */
const asksFirst = () => window.matchMedia("(max-width: 767px), (pointer: coarse)").matches;

/** Continue Watching. Each card acts on the server it is from. */
export function BegunRow(props: {
  readonly row: readonly Begun[];
  readonly of: Servers;
  /** Home's, whose cards need nothing of their own. */
  readonly server: VerifiedServer;
}) {
  const { row, server } = props;
  const [chosen, setChosen] = useState<Begun | null>(null);
  const { cardsOf } = props.of;
  const isOwn = (begun: Begun) => begun.server.machineIdentifier === server.machineIdentifier;
  if (row.length === 0 && chosen === null) return null;
  const drawer = chosen ?? { server, item: null };
  const drawerActions = cardsOf(drawer.server);
  return (
    <>
      {row.length > 0 ? (
        <MediaCarousel header={<RowTitle>Continue Watching</RowTitle>}>
          {row.map((begun, index) => {
            const actions = cardsOf(begun.server);
            const key = Begun.key(begun);
            const tile = (
              <ItemTile
                key={key}
                item={begun.item}
                priority={index < 6}
                onSelect={actions.onSelect}
                onPlay={actions.onPlay}
                onWatchTogether={actions.onWatchTogether}
                onRemoveFromContinueWatching={actions.onRemoveFromContinueWatching}
                onNavigateClick={(event) => {
                  if (!asksFirst()) return;
                  event.preventDefault();
                  // A song has nothing to ask.
                  if (begun.item.type === "track") actions.onPlay(begun.item);
                  else setChosen(begun);
                }}
              />
            );
            return isOwn(begun) ? (
              tile
            ) : (
              <OfServer key={key} server={begun.server} of={props.of}>
                {tile}
              </OfServer>
            );
          })}
        </MediaCarousel>
      ) : null}
      <OfServer server={drawer.server} of={props.of}>
        <ContinueWatchingDrawer
          item={drawer.item}
          open={chosen !== null}
          onOpenChange={(open) => {
            if (!open) setChosen(null);
          }}
          serverName={drawer.server.name}
          onPlay={drawerActions.onPlay}
          onRestart={drawerActions.onRestart}
          onWatchTogether={drawerActions.onWatchTogether}
          onViewDetails={drawerActions.onSelect}
          onRemove={drawerActions.onRemoveFromContinueWatching}
        />
      </OfServer>
    </>
  );
}

/** How long the pictures on screen have the connection for themselves. */
const restMs = 1_000;

/** Around Home's rows, and around the skeleton of them. */
export const homeClass =
  "flex min-w-0 flex-1 flex-col gap-4 py-3 pb-24 sm:gap-8 sm:py-4 md:gap-10 md:pb-8";

export function Home(props: HomeProps) {
  const { catalog, rooms = null, begun } = props;
  const hubs = homeRows(catalog);
  const now: readonly HomeRow[] = [
    ...(rooms === null ? [] : [{ id: "rooms", kind: "Own" as const, node: rooms }]),
    ...(begun === null ? [] : [{ id: "begun", kind: "Own" as const, node: begun }]),
    ...hubs.map((hub) => ({ id: `hub:${hub.id}`, kind: "Hub" as const, hub })),
  ];
  const { rows, list, onPress } = useSettledRows(now, props.isShown ?? true);
  const warm = useWarm();
  // The rest of Home, for whoever scrolls to it, once what is on screen has had its turn.
  useEffect(() => {
    if (warm === undefined) return;
    let stop = () => {};
    const timer = setTimeout(() => {
      stop = warm.posters(catalog.hubs.flatMap(({ items }) => items));
    }, restMs);
    return () => {
      clearTimeout(timer);
      stop();
    };
  }, [warm, catalog.hubs]);

  return (
    <div ref={list} className={homeClass} onClickCapture={onPress}>
      {rows.map((row) =>
        row.kind === "Own" ? (
          <Fragment key={row.id}>{row.node}</Fragment>
        ) : (
          <HubRow key={row.id} hub={row.hub} of={props} />
        ),
      )}

      {rows.length === 0 ? (
        <p className="text-muted-foreground px-4 text-sm md:px-8">
          {catalog.server.name} has nothing to show on Home yet. Add movies or shows to it in Plex
          and they appear here.
        </p>
      ) : null}
    </div>
  );
}

type HomeRow =
  | { readonly id: string; readonly kind: "Own"; readonly node: ReactNode }
  | { readonly id: string; readonly kind: "Hub"; readonly hub: HomeHub };

function HubRow(props: {
  readonly hub: HomeHub;
  readonly of: Pick<HomeProps, "onSelect" | "onPlay" | "onWatchTogether" | "onOpenHub">;
}) {
  const { hub, of } = props;
  return (
    <MediaCarousel
      header={
        hub.key === undefined ? (
          <RowTitle>{hub.title}</RowTitle>
        ) : (
          <HubLink hub={{ key: hub.key, title: hub.title }} onOpen={of.onOpenHub} />
        )
      }
    >
      {hub.items.map((item, index) => (
        <ItemTile
          key={item.ratingKey}
          item={item}
          priority={index < 6}
          onSelect={of.onSelect}
          onPlay={of.onPlay}
          onWatchTogether={of.onWatchTogether}
        />
      ))}
    </MediaCarousel>
  );
}

/** One of the server's rows, by the list it has of everything in it. */
export type HubPage = { readonly key: string; readonly title: string };

/** The title of one of the server's rows, which opens everything in it. */
export function HubLink(props: { readonly hub: HubPage; readonly onOpen: (hub: HubPage) => void }) {
  const { hub } = props;
  return (
    <RowLink
      route={{ kind: "Hub", key: hub.key, title: hub.title }}
      onOpen={() => props.onOpen(hub)}
    >
      {hub.title}
    </RowLink>
  );
}

/** A row title that opens everything in the row. */
function RowLink(props: {
  readonly route: Route;
  readonly onOpen: () => void;
  readonly children: string;
}) {
  const hrefOf = useServerHref();
  return (
    <h2 className="text-xl font-semibold tracking-tight sm:text-2xl">
      <a
        href={hrefOf(props.route)}
        onClick={(event) => InAppLink.follow(event, props.onOpen)}
        className="group focus-visible:ring-ring inline-flex items-center gap-1 rounded-sm outline-none focus-visible:ring-2"
      >
        {props.children}
        <ChevronRight
          aria-hidden="true"
          className="text-muted-foreground size-5 transition-transform group-hover:translate-x-0.5"
        />
      </a>
    </h2>
  );
}

export function WatchlistTile(props: {
  readonly entry: WatchlistEntry;
  readonly priority?: boolean;
  readonly onSelect: (entry: WatchlistEntry) => void;
}) {
  const { entry } = props;
  return (
    <MediaPosterCard
      title={entry.title}
      subtitle={entry.year === undefined ? undefined : String(entry.year)}
      thumb={entry.thumb}
      shape="poster"
      priority={props.priority ?? false}
      onOpen={() => props.onSelect(entry)}
    />
  );
}

export function RowTitle({ children }: { readonly children: string }) {
  return <h2 className="w-fit text-xl font-semibold tracking-tight sm:text-2xl">{children}</h2>;
}
