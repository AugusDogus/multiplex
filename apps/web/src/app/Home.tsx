import { ChevronRight } from "lucide-react";
import { useState } from "react";
import { Skelly } from "use-skelly/react";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import { type Channel, Library, MediaKind, type MediaItem } from "../client/library";
import type { PinnedSource } from "../client/pinnedSources";
import type { Room } from "../client/together";
import { Together } from "../client/together";
import type { WatchlistEntry } from "../client/watchlist";
import { ContinueWatchingDrawer } from "../components/v1/ContinueWatchingDrawer";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard, type PosterCardShape } from "../components/v1/MediaPosterCard";
import { WatchTogetherRow } from "../components/v1/WatchTogetherRow";
import { InAppLink } from "./inAppLink";
import { usePosterActions } from "./posterActions";
import { Route } from "./router";

export type Catalog = {
  readonly server: VerifiedServer;
  readonly libraries: readonly Library[];
  readonly channels: readonly Channel[];
  readonly continueWatching: readonly MediaItem[];
  /** The account's synced sidebar pins, across every server, in the account's order. */
  readonly pinned: readonly PinnedSource[];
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
    const code = Library.episodeCode(item);
    return [code, item.title].filter((part) => part && part.length > 0).join(" · ") || undefined;
  }
  const facts = [
    item.year === undefined ? undefined : String(item.year),
    item.type === "movie" && item.duration ? Format.duration(item.duration) : undefined,
  ].filter((v): v is string => v !== undefined);
  return facts.length > 0 ? facts.join(" · ") : undefined;
}

export const canWatchTogether = (item: MediaItem) =>
  Library.isPlayable(item) && ["movie", "episode", "clip"].includes(item.type);

export type Feature = {
  readonly item: MediaItem;
  readonly title: string;
  readonly meta: readonly string[];
  readonly art: string | undefined;
  readonly action: "Resume" | "Play";
};

export const Feature = {
  of: (catalog: Catalog): Feature | undefined => {
    const item =
      catalog.continueWatching.find(canWatchTogether) ??
      catalog.libraries.flatMap((l) => l.items).find(canWatchTogether);
    if (item === undefined) return undefined;
    const episode = item.type === "episode";
    const time =
      item.viewOffset && item.duration && item.viewOffset < item.duration
        ? Format.remainingTime(item.duration, item.viewOffset)
        : item.duration
          ? Format.duration(item.duration)
          : undefined;
    const meta = episode
      ? [Library.episodeCode(item), item.title, time]
      : [item.year === undefined ? undefined : String(item.year), time];
    return {
      item,
      title: episode ? (item.grandparentTitle ?? item.title) : item.title,
      meta: meta.filter((v): v is string => v !== undefined && v !== ""),
      art: (episode ? (item.grandparentArt ?? item.art) : item.art) ?? item.thumb,
      action: Library.progress(item) === undefined ? "Play" : "Resume",
    };
  },

  resumeShelf: (
    continueWatching: readonly MediaItem[],
    feature: Feature | undefined,
  ): readonly MediaItem[] =>
    feature && continueWatching.length > 3
      ? continueWatching.filter((i) => i.ratingKey !== feature.item.ratingKey)
      : continueWatching,
} as const;

export function ItemTile(props: {
  readonly server: VerifiedServer;
  readonly item: MediaItem;
  readonly channels: readonly Channel[];
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay?: ((item: MediaItem) => void) | undefined;
  readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
}) {
  const { item } = props;
  const actions = usePosterActions();
  const watchlisted = actions?.isOnWatchlist(item);
  return (
    <MediaPosterCard
      title={itemDisplayTitle(item)}
      subtitle={itemSubtitle(item)}
      thumb={itemPosterThumb(item)}
      shape={cardShape(item)}
      href={Route.format({ kind: "Item", ratingKey: item.ratingKey })}
      progress={Library.progress(item)}
      watched={Library.isWatched(item)}
      onOpen={() => props.onSelect(item)}
      onPlay={props.onPlay && Library.isPlayable(item) ? () => props.onPlay?.(item) : undefined}
      onWatchTogether={
        props.onWatchTogether && canWatchTogether(item)
          ? () => props.onWatchTogether?.(item)
          : undefined
      }
      onMarkWatched={
        actions && Library.canMarkWatched(item) && !actions.isWatched(item)
          ? () => actions.onSetWatched(item, true)
          : undefined
      }
      onMarkUnwatched={
        actions &&
        Library.canMarkWatched(item) &&
        (actions.isWatched(item) || actions.hasWatchProgress(item))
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
      onGetInfo={actions && Library.isPlayable(item) ? () => actions.onGetInfo(item) : undefined}
    />
  );
}

export function ChannelTile(props: {
  readonly server: VerifiedServer;
  readonly channel: Channel;
  readonly onTune: (channel: Channel) => void;
}) {
  const { channel } = props;
  return (
    <MediaPosterCard
      title={channel.title}
      subtitle={channel.callSign}
      thumb={channel.thumb}
      shape="channel"
      badge={channel.vcn ?? channel.callSign ?? "TV"}
      live
      onOpen={() => props.onTune(channel)}
      onPlay={() => props.onTune(channel)}
    />
  );
}

export interface HomeProps {
  readonly catalog: Catalog;
  readonly watchlist: WatchlistState;
  readonly rooms?: readonly Room[] | undefined;
  readonly onOpenRoom?: ((roomId: string) => void) | undefined;
  readonly onSelectWatchlist: (entry: WatchlistEntry) => void;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
  readonly onRemoveFromContinueWatching?: ((item: MediaItem) => void) | undefined;
  readonly onTune: (channel: Channel) => void;
  readonly onOpenLibrary: (kind: MediaKind) => void;
  readonly onOpenSection?: ((sectionKey: string) => void) | undefined;
  readonly loading?: boolean;
}

const PLACEHOLDER_ITEMS: readonly MediaItem[] = Array.from({ length: 8 }, (_, index) => ({
  ratingKey: `placeholder-${index}`,
  key: `/library/metadata/placeholder-${index}`,
  type: "movie",
  title: "Placeholder Title",
  year: 2025,
}));

export function Home(props: HomeProps) {
  const { catalog, loading = false } = props;
  const actions = usePosterActions();
  const [drawerItem, setDrawerItem] = useState<MediaItem | null>(null);
  const rooms = props.rooms ?? [];
  const allItems = catalog.libraries.flatMap((l) => l.items);
  const itemByKey = new Map(
    [...catalog.continueWatching, ...allItems].map((item) => [item.key, item]),
  );

  const continueWatchingItems = loading ? PLACEHOLDER_ITEMS : catalog.continueWatching;
  const watchlistEntries = props.watchlist.kind === "Known" ? props.watchlist.entries : [];

  const shelves = loading
    ? [
        {
          key: "skelly-movies",
          title: "Movies",
          kind: "movies" as MediaKind,
          items: PLACEHOLDER_ITEMS,
        },
        {
          key: "skelly-tv",
          title: "TV Shows",
          kind: "tv" as MediaKind,
          items: PLACEHOLDER_ITEMS,
        },
      ]
    : catalog.libraries
        .map((lib) => ({
          key: lib.section.key,
          title: lib.section.title || MediaKind.label(lib.kind),
          kind: lib.kind,
          items: lib.items.filter((item) => shelfTypes[lib.kind].includes(item.type)),
        }))
        .filter((shelf) => shelf.items.length > 0);

  return (
    <Skelly name="home-v1" loading={loading} visual="shimmer">
      <div className="flex min-w-0 flex-1 flex-col gap-8 py-6 pb-24 md:gap-10 md:pb-8">
        {!loading && rooms.length > 0 && props.onOpenRoom ? (
          <WatchTogetherRow
            rooms={rooms}
            thumbOf={(room) => {
              const parsed = room.sourceUri ? Together.parseSourceUri(room.sourceUri) : undefined;
              return parsed ? itemByKey.get(parsed.key)?.thumb : undefined;
            }}
            onOpenRoom={props.onOpenRoom}
          />
        ) : null}

        {continueWatchingItems.length > 0 ? (
          <MediaCarousel
            header={<h2 className="text-2xl font-semibold tracking-tight">Continue Watching</h2>}
          >
            {continueWatchingItems.map((item, index) => (
              <MediaPosterCard
                key={item.ratingKey}
                title={itemDisplayTitle(item)}
                subtitle={itemSubtitle(item)}
                thumb={itemPosterThumb(item)}
                shape="poster"
                href={
                  loading ? undefined : Route.format({ kind: "Item", ratingKey: item.ratingKey })
                }
                progress={loading ? undefined : Library.progress(item)}
                watched={!loading && Library.isWatched(item)}
                priority={index < 6}
                skeleton={loading}
                onOpen={() => props.onSelect(item)}
                onNavigateClick={
                  loading
                    ? undefined
                    : (event) => {
                        if (
                          typeof window !== "undefined" &&
                          window.matchMedia("(max-width: 767px)").matches
                        ) {
                          event.preventDefault();
                          setDrawerItem(item);
                        }
                      }
                }
                onPlay={loading ? undefined : () => props.onPlay(item)}
                onWatchTogether={
                  !loading && canWatchTogether(item) ? () => props.onWatchTogether(item) : undefined
                }
                onMarkWatched={
                  !loading && actions && Library.canMarkWatched(item) && !actions.isWatched(item)
                    ? () => actions.onSetWatched(item, true)
                    : undefined
                }
                onMarkUnwatched={
                  !loading &&
                  actions &&
                  Library.canMarkWatched(item) &&
                  (actions.isWatched(item) || actions.hasWatchProgress(item))
                    ? () => actions.onSetWatched(item, false)
                    : undefined
                }
                onToggleWatchlist={
                  !loading && actions && actions.isOnWatchlist(item) !== undefined
                    ? () => actions.onToggleWatchlist(item, !actions.isOnWatchlist(item))
                    : undefined
                }
                onWatchlist={!loading ? actions?.isOnWatchlist(item) : undefined}
                onAddToPlaylist={
                  !loading && actions ? () => actions.onAddToPlaylist(item) : undefined
                }
                onGetInfo={
                  !loading && actions && Library.isPlayable(item)
                    ? () => actions.onGetInfo(item)
                    : undefined
                }
                onRemoveFromContinueWatching={
                  !loading && props.onRemoveFromContinueWatching
                    ? () => props.onRemoveFromContinueWatching?.(item)
                    : undefined
                }
              />
            ))}
          </MediaCarousel>
        ) : null}

        {!loading && watchlistEntries.length > 0 ? (
          <MediaCarousel
            header={
              <div className="flex flex-col gap-0.5">
                <h2 className="text-2xl font-semibold tracking-tight">Watchlist</h2>
                <p className="text-muted-foreground text-xs">Plex Discover</p>
              </div>
            }
          >
            {watchlistEntries.map((entry, index) => (
              <MediaPosterCard
                key={entry.ratingKey}
                title={entry.title}
                subtitle={entry.year === undefined ? undefined : String(entry.year)}
                thumb={entry.thumb}
                shape="poster"
                priority={index < 6}
                skeleton={loading}
                onOpen={() => props.onSelectWatchlist(entry)}
              />
            ))}
          </MediaCarousel>
        ) : null}

        {!loading && catalog.channels.length > 0 ? (
          <MediaCarousel
            header={
              <div className="flex flex-col gap-0.5">
                <a
                  href={Route.format({ kind: "Library", media: "liveTv" })}
                  onClick={(event) => InAppLink.follow(event, () => props.onOpenLibrary("liveTv"))}
                  className="group inline-flex items-center gap-1 text-2xl font-semibold tracking-tight hover:underline"
                >
                  <span>Live TV</span>
                  <ChevronRight className="text-muted-foreground size-5 transition-transform group-hover:translate-x-0.5" />
                </a>
                <p className="text-muted-foreground text-xs">{catalog.server.name}</p>
              </div>
            }
          >
            {catalog.channels.slice(0, 20).map((channel) => (
              <ChannelTile
                key={channel.id}
                server={catalog.server}
                channel={channel}
                onTune={props.onTune}
              />
            ))}
          </MediaCarousel>
        ) : null}

        {shelves.map((shelf) => {
          const href = loading
            ? undefined
            : props.onOpenSection
              ? Route.format({ kind: "Section", sectionKey: shelf.key })
              : Route.format({ kind: "Library", media: shelf.kind });
          return (
            <MediaCarousel
              key={shelf.key}
              header={
                <div className="flex flex-col gap-0.5">
                  {href ? (
                    <a
                      href={href}
                      onClick={(event) =>
                        InAppLink.follow(event, () =>
                          props.onOpenSection
                            ? props.onOpenSection(shelf.key)
                            : props.onOpenLibrary(shelf.kind),
                        )
                      }
                      className="group inline-flex items-center gap-1 text-2xl font-semibold tracking-tight hover:underline"
                    >
                      <span>{shelf.title}</span>
                      <ChevronRight className="text-muted-foreground size-5 transition-transform group-hover:translate-x-0.5" />
                    </a>
                  ) : (
                    <h2 className="text-2xl font-semibold tracking-tight">{shelf.title}</h2>
                  )}
                  <p className="text-muted-foreground text-xs">{catalog.server.name}</p>
                </div>
              }
            >
              {shelf.items.slice(0, 24).map((item, index) => (
                <MediaPosterCard
                  key={item.ratingKey}
                  title={itemDisplayTitle(item)}
                  subtitle={itemSubtitle(item)}
                  thumb={itemPosterThumb(item)}
                  shape={cardShape(item)}
                  href={
                    loading ? undefined : Route.format({ kind: "Item", ratingKey: item.ratingKey })
                  }
                  progress={loading ? undefined : Library.progress(item)}
                  watched={!loading && Library.isWatched(item)}
                  priority={index < 6}
                  skeleton={loading}
                  onOpen={() => props.onSelect(item)}
                  onPlay={
                    !loading && Library.isPlayable(item) ? () => props.onPlay(item) : undefined
                  }
                  onWatchTogether={
                    !loading && canWatchTogether(item)
                      ? () => props.onWatchTogether(item)
                      : undefined
                  }
                  onMarkWatched={
                    !loading && actions && Library.canMarkWatched(item) && !actions.isWatched(item)
                      ? () => actions.onSetWatched(item, true)
                      : undefined
                  }
                  onMarkUnwatched={
                    !loading &&
                    actions &&
                    Library.canMarkWatched(item) &&
                    (actions.isWatched(item) || actions.hasWatchProgress(item))
                      ? () => actions.onSetWatched(item, false)
                      : undefined
                  }
                  onToggleWatchlist={
                    !loading && actions && actions.isOnWatchlist(item) !== undefined
                      ? () => actions.onToggleWatchlist(item, !actions.isOnWatchlist(item))
                      : undefined
                  }
                  onWatchlist={!loading ? actions?.isOnWatchlist(item) : undefined}
                  onAddToPlaylist={
                    !loading && actions ? () => actions.onAddToPlaylist(item) : undefined
                  }
                  onGetInfo={
                    !loading && actions && Library.isPlayable(item)
                      ? () => actions.onGetInfo(item)
                      : undefined
                  }
                />
              ))}
            </MediaCarousel>
          );
        })}

        {!loading &&
        catalog.continueWatching.length === 0 &&
        shelves.length === 0 &&
        catalog.channels.length === 0 ? (
          <div className="text-muted-foreground px-4 text-sm md:px-8">
            No libraries are available on {catalog.server.name}.
          </div>
        ) : null}

        {!loading ? (
          <ContinueWatchingDrawer
            item={drawerItem}
            open={drawerItem !== null}
            onOpenChange={(open) => {
              if (!open) setDrawerItem(null);
            }}
            onPlay={props.onPlay}
            onWatchTogether={props.onWatchTogether}
            onViewDetails={props.onSelect}
            onRemove={props.onRemoveFromContinueWatching}
          />
        ) : null}
      </div>
    </Skelly>
  );
}
