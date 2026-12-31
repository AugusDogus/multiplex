import { ChevronRight } from "lucide-react";
import { memo, type MouseEvent, type ReactNode, useState } from "react";
import { Skelly } from "use-skelly/react";
import type { HomeHub, LibraryPivots } from "../client/browse";
import type { VerifiedServer } from "../client/discovery";
import { type Channel, Library, type MediaKind, type MediaItem } from "../client/library";
import type { PinnedSource } from "../client/pinnedSources";
import type { WatchlistEntry } from "../client/watchlist";
import { Begun } from "./begun";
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
  /** Account watchlist fetched in parallel with the catalog so Home renders with zero CLS. */
  readonly watchlist?: readonly WatchlistEntry[] | undefined;
};

/** What a server says of itself, without what the account keeps on plex.tv. */
export type ServerCatalog = Omit<Catalog, "pinned" | "watchlist">;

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
  readonly watchlist: WatchlistState;
  /** The row of Watch Together rooms. */
  readonly rooms?: ReactNode;
  /** Continue Watching, of every server. */
  readonly begun: ReactNode;
  readonly onSelectWatchlist: (entry: WatchlistEntry) => void;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
  readonly onOpenHub: (hub: HubPage) => void;
  readonly onOpenWatchlist: () => void;
  readonly loading?: boolean;
}

const PLACEHOLDER_ITEMS: readonly MediaItem[] = Array.from({ length: 14 }, (_, index) => ({
  ratingKey: `placeholder-${index}`,
  key: `/library/metadata/placeholder-${index}`,
  type: "movie",
  title: ["A Placeholder", "Placeholder", "A Longer Placeholder"][index % 3] ?? "",
  year: 2025,
}));

const placeholderHubs: readonly HomeHub[] = ["Recently Added Movies", "Recently Added TV"].map(
  (title) => ({ id: title, title, items: PLACEHOLDER_ITEMS }),
);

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
  /** Nothing is there yet, but it may be about to be. */
  readonly isComing: boolean;
  readonly of: Servers;
  /** Home's, whose cards need nothing of their own. */
  readonly server: VerifiedServer;
  /** The viewer points at the row, touches it or moves it. */
  readonly onTouch: () => void;
}) {
  const { row, server, onTouch } = props;
  const [chosen, setChosen] = useState<Begun | null>(null);
  const { cardsOf } = props.of;
  const isOwn = (begun: Begun) => begun.server.machineIdentifier === server.machineIdentifier;
  if (row.length === 0 && !props.isComing && chosen === null) return null;
  const drawer = chosen ?? { server, item: null };
  const drawerActions = cardsOf(drawer.server);
  return (
    <>
      {row.length > 0 || props.isComing ? (
        <div
          className="contents"
          onPointerOver={onTouch}
          onPointerDown={onTouch}
          onFocus={onTouch}
          onWheel={onTouch}
        >
          <MediaCarousel header={<RowTitle>Continue Watching</RowTitle>}>
            {props.isComing
              ? PLACEHOLDER_ITEMS.map(placeholderCard)
              : row.map((begun, index) => {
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
        </div>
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

export function Home(props: HomeProps) {
  const { catalog, loading = false } = props;
  const hubs = loading ? placeholderHubs : homeRows(catalog);
  const watchlist = props.watchlist.kind === "Known" ? props.watchlist.entries : [];
  const empty = props.begun === null && hubs.length === 0;

  return (
    // Unnamed, or it would measure every element on Home each time it opens, to draw this skeleton
    // from. The placeholder cards are already its shape.
    <Skelly loading={loading} visual="shimmer">
      <div className="flex min-w-0 flex-1 flex-col gap-8 py-4 pb-24 md:gap-10 md:pb-8">
        {loading ? null : props.rooms}

        {loading ? (
          <MediaCarousel header={<RowTitle>Continue Watching</RowTitle>}>
            {PLACEHOLDER_ITEMS.map(placeholderCard)}
          </MediaCarousel>
        ) : (
          props.begun
        )}

        {!loading && watchlist.length > 0 ? (
          <MediaCarousel
            header={
              <RowLink route={{ kind: "Watchlist" }} onOpen={props.onOpenWatchlist}>
                Watchlist
              </RowLink>
            }
          >
            {watchlist.map((entry, index) => (
              <WatchlistTile
                key={entry.ratingKey}
                entry={entry}
                priority={index < 6}
                onSelect={props.onSelectWatchlist}
              />
            ))}
          </MediaCarousel>
        ) : null}

        {hubs.map((hub) => (
          <MediaCarousel
            key={hub.id}
            header={
              loading || hub.key === undefined ? (
                <RowTitle>{hub.title}</RowTitle>
              ) : (
                <HubLink hub={{ key: hub.key, title: hub.title }} onOpen={props.onOpenHub} />
              )
            }
          >
            {loading
              ? hub.items.map(placeholderCard)
              : hub.items.map((item, index) => (
                  <ItemTile
                    key={item.ratingKey}
                    item={item}
                    priority={index < 6}
                    onSelect={props.onSelect}
                    onPlay={props.onPlay}
                    onWatchTogether={props.onWatchTogether}
                  />
                ))}
          </MediaCarousel>
        ))}

        {!loading && empty ? (
          <p className="text-muted-foreground px-4 text-sm md:px-8">
            {catalog.server.name} has nothing to show on Home yet. Add movies or shows to it in Plex
            and they appear here.
          </p>
        ) : null}
      </div>
    </Skelly>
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
    <h2 className="text-2xl font-semibold tracking-tight">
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
  return <h2 className="w-fit text-2xl font-semibold tracking-tight">{children}</h2>;
}

const placeholderCard = (item: MediaItem) => (
  <MediaPosterCard
    key={item.ratingKey}
    title={item.title}
    subtitle={itemSubtitle(item)}
    shape="poster"
    skeleton
    onOpen={() => {}}
  />
);
