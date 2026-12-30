import { ChevronRight } from "lucide-react";
import { memo, type MouseEvent, useState } from "react";
import { Skelly } from "use-skelly/react";
import type { HomeHub, LibraryPivots } from "../client/browse";
import type { VerifiedServer } from "../client/discovery";
import { type Channel, Library, type MediaKind, type MediaItem } from "../client/library";
import type { PinnedSource } from "../client/pinnedSources";
import type { Room } from "../client/together";
import { Together } from "../client/together";
import type { WatchlistEntry } from "../client/watchlist";
import { ContinueWatchingDrawer } from "../components/v1/ContinueWatchingDrawer";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard, type PosterCardShape } from "../components/v1/MediaPosterCard";
import { WatchTogetherRow } from "../components/v1/WatchTogetherRow";
import { InAppLink } from "./inAppLink";
import { hasEpisodes } from "./nextEpisode";
import { usePosterActions } from "./posterActions";
import type { Route } from "./router";
import { useServerHref } from "./serverImages";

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
  /** Account watchlist fetched in parallel with the catalog so Home renders with zero CLS. */
  readonly watchlist?: readonly WatchlistEntry[] | undefined;
};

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

export function itemPosterThumb(item: MediaItem): string | undefined {
  if (item.type === "episode")
    return (
      item.grandparentThumb ?? item.parentThumb ?? item.thumb ?? item.grandparentArt ?? item.art
    );
  return item.thumb ?? item.art;
}

function itemSubtitle(item: MediaItem): string | undefined {
  if (item.type === "episode") {
    const lines = [item.title, Library.episodeCode(item)].filter(Boolean);
    return lines.length > 0 ? lines.join("\n") : undefined;
  }
  if (item.year !== undefined) return String(item.year);
  return item.type === "show" ? "TV Show" : undefined;
}

/** A show or season is watched from the episode it goes on with. */
export const canWatchTogether = (item: MediaItem) =>
  hasEpisodes(item) ||
  (Library.isPlayable(item) && ["movie", "episode", "clip"].includes(item.type));

/** Memoized, so a grid that grows by a page only draws the new page. */
export const ItemTile = memo(function ItemTile(props: {
  readonly item: MediaItem;
  readonly priority?: boolean;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay?: ((item: MediaItem) => void) | undefined;
  readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
  /** Set for a Continue Watching card. */
  readonly onRemoveFromContinueWatching?: ((item: MediaItem) => void) | undefined;
  readonly onNavigateClick?: ((event: MouseEvent) => void) | undefined;
}) {
  const { item } = props;
  const actions = usePosterActions();
  const hrefOf = useServerHref();
  const watchlisted = actions?.isOnWatchlist(item);
  return (
    <MediaPosterCard
      title={itemDisplayTitle(item)}
      subtitle={itemSubtitle(item)}
      thumb={itemPosterThumb(item)}
      shape={cardShape(item)}
      href={hrefOf({ kind: "Item", ratingKey: item.ratingKey })}
      progress={Library.progress(item)}
      watched={Library.isWatched(item)}
      priority={props.priority ?? false}
      onOpen={() => props.onSelect(item)}
      onNavigateClick={props.onNavigateClick}
      onRemoveFromContinueWatching={
        props.onRemoveFromContinueWatching
          ? () => props.onRemoveFromContinueWatching?.(item)
          : undefined
      }
      onPlay={
        props.onPlay && (Library.isPlayable(item) || hasEpisodes(item))
          ? () => props.onPlay?.(item)
          : undefined
      }
      onWatchTogether={
        props.onWatchTogether && canWatchTogether(item)
          ? () => props.onWatchTogether?.(item)
          : undefined
      }
      onMarkWatched={
        actions && Library.markOffered(item) === "Watched"
          ? () => actions.onSetWatched(item, true)
          : undefined
      }
      onMarkUnwatched={
        actions && Library.markOffered(item) === "Unwatched"
          ? () => actions.onSetWatched(item, false)
          : undefined
      }
      onToggleWatchlist={
        actions && watchlisted !== undefined
          ? () => actions.onToggleWatchlist(item, !watchlisted)
          : undefined
      }
      onWatchlist={watchlisted}
      onAddToPlaylist={actions ? () => actions.onAddToPlaylist(item) : undefined}
      onGetInfo={
        actions && (Library.isPlayable(item) || item.type === "photo")
          ? () => actions.onGetInfo(item)
          : undefined
      }
      onQueue={actions?.canQueue(item) ? (end) => actions.onQueue(item, end) : undefined}
    />
  );
});

export interface HomeProps {
  readonly catalog: Catalog;
  readonly watchlist: WatchlistState;
  readonly rooms?: readonly Room[] | undefined;
  readonly onOpenRoom?: ((roomId: string) => void) | undefined;
  readonly onSelectWatchlist: (entry: WatchlistEntry) => void;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
  /** Plays from the start, whatever was watched. */
  readonly onRestart: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
  readonly onRemoveFromContinueWatching?: ((item: MediaItem) => void) | undefined;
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

const onPhone = () => window.matchMedia("(max-width: 767px)").matches;

export function Home(props: HomeProps) {
  const { catalog, loading = false } = props;
  const [drawerItem, setDrawerItem] = useState<MediaItem | null>(null);
  const rooms = props.rooms ?? [];
  const itemByKey = new Map(
    [...catalog.continueWatching, ...catalog.libraries.flatMap((l) => l.items)].map((item) => [
      item.key,
      item,
    ]),
  );
  const hubs = loading ? placeholderHubs : homeRows(catalog);
  const watchlist = props.watchlist.kind === "Known" ? props.watchlist.entries : [];
  const empty = catalog.continueWatching.length === 0 && hubs.length === 0;

  return (
    // Unnamed, or it would measure every element on Home each time it opens, to draw this skeleton
    // from. The placeholder cards are already its shape.
    <Skelly loading={loading} visual="shimmer">
      <div className="flex min-w-0 flex-1 flex-col gap-8 py-4 pb-24 md:gap-10 md:pb-8">
        {!loading && rooms.length > 0 && props.onOpenRoom ? (
          <WatchTogetherRow
            rooms={rooms}
            thumbOf={(room) => {
              const parsed = room.sourceUri ? Together.parseSourceUri(room.sourceUri) : undefined;
              // Keys repeat across servers, so another server's room never borrows a poster here.
              return parsed?.machineIdentifier === catalog.server.machineIdentifier
                ? itemByKey.get(parsed.key)?.thumb
                : undefined;
            }}
            onOpenRoom={props.onOpenRoom}
          />
        ) : null}

        {loading || catalog.continueWatching.length > 0 ? (
          <MediaCarousel header={<RowTitle>Continue Watching</RowTitle>}>
            {loading
              ? PLACEHOLDER_ITEMS.map(placeholderCard)
              : catalog.continueWatching.map((item, index) => (
                  <ItemTile
                    key={item.ratingKey}
                    item={item}
                    priority={index < 6}
                    onSelect={props.onSelect}
                    onPlay={props.onPlay}
                    onWatchTogether={props.onWatchTogether}
                    onRemoveFromContinueWatching={props.onRemoveFromContinueWatching}
                    onNavigateClick={(event) => {
                      if (!onPhone()) return;
                      event.preventDefault();
                      setDrawerItem(item);
                    }}
                  />
                ))}
          </MediaCarousel>
        ) : null}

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

        {!loading ? (
          <ContinueWatchingDrawer
            item={drawerItem}
            open={drawerItem !== null}
            onOpenChange={(open) => {
              if (!open) setDrawerItem(null);
            }}
            serverName={catalog.server.name}
            onPlay={props.onPlay}
            onRestart={props.onRestart}
            onWatchTogether={props.onWatchTogether}
            onViewDetails={props.onSelect}
            onRemove={props.onRemoveFromContinueWatching}
          />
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
