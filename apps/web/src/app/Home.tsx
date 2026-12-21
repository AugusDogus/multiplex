import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import { type Channel, Library, MediaKind, type MediaItem } from "../client/library";
import type { PinnedSource } from "../client/pinnedSources";
import type { WatchlistEntry } from "../client/watchlist";
import { Hero, Shelf, type ShelfTileNav, Tile, type TileShape } from "../components/ui";

export type Catalog = {
  readonly server: VerifiedServer;
  readonly libraries: readonly Library[];
  readonly channels: readonly Channel[];
  readonly continueWatching: readonly MediaItem[];
  /** The account's synced sidebar pins, across every server, in the account's order. */
  readonly pinned: readonly PinnedSource[];
};

/**
 * The account's Plex Discover watchlist as this browser knows it. It loads after the catalog and
 * stays `Unknown` when Discover cannot be reached, so watchlist controls only show real state.
 */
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

function tileShape(item: MediaItem, channels: readonly Channel[]): TileShape {
  switch (item.type) {
    case "episode":
    case "clip":
      return { kind: "still" };
    case "channel": {
      const channel = channels.find((c) => c.id === item.ratingKey);
      return { kind: "channel", badge: channel?.vcn ?? channel?.callSign ?? "TV", live: true };
    }
    case "artist":
    case "album":
    case "track":
      return { kind: "square" };
    case "photo":
    case "photoalbum":
      return { kind: "photo" };
    default:
      return { kind: "poster" };
  }
}

function subtitle(item: MediaItem) {
  if (item.type === "episode" && item.index !== undefined) return `Episode ${item.index}`;
  const facts = [
    item.year === undefined ? undefined : String(item.year),
    item.type === "movie" && item.duration ? Format.duration(item.duration) : undefined,
  ].filter((v): v is string => v !== undefined);
  return facts.length > 0 ? facts.join(" · ") : undefined;
}

/**
 * Watch Together shares one file's timeline, so it needs a library leaf. Live TV channels have no
 * shared position on Plex and never offer it.
 */
export const canWatchTogether = (item: MediaItem) =>
  Library.isPlayable(item) && ["movie", "episode", "clip"].includes(item.type);

/** What the Home hero shows: the next thing to resume, else the first watchable title. */
export type Feature = {
  readonly item: MediaItem;
  readonly title: string;
  readonly meta: readonly string[];
  readonly art: string | undefined;
  readonly action: "Resume" | "Play";
};

export const Feature = {
  /**
   * Episodes present as their show (show art and title) with the episode in the meta line:
   * `S10 · E10 · The White Hole · 4m left`. Resuming items show the time left, not the runtime.
   */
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

  /**
   * Continue Watching under the hero: a full row drops the featured item so it is not shown
   * twice, as on iOS, Android and Desktop; a short row keeps it so the shelf never looks empty.
   */
  resumeShelf: (
    continueWatching: readonly MediaItem[],
    feature: Feature | undefined,
  ): readonly MediaItem[] =>
    feature !== undefined && continueWatching.length >= 4
      ? continueWatching.filter((i) => i.ratingKey !== feature.item.ratingKey)
      : continueWatching,
} as const;

export function ItemTile(props: {
  readonly server: VerifiedServer;
  readonly item: MediaItem;
  readonly channels: readonly Channel[];
  readonly onSelect: (item: MediaItem) => void;
  readonly nav?: ShelfTileNav;
}) {
  const { item, server } = props;
  const shape = tileShape(item, props.channels);
  const wide = shape.kind === "still" || shape.kind === "channel";
  const sub = subtitle(item);
  const progress = Library.progress(item);
  return (
    <Tile
      shape={shape}
      title={item.title}
      {...(sub ? { subtitle: sub } : {})}
      {...(item.thumb
        ? { imageUrl: Library.imageUrl(server, item.thumb, wide ? 640 : 400, wide ? 360 : 600) }
        : {})}
      {...(progress === undefined ? {} : { progress })}
      watched={Library.isWatched(item)}
      onSelect={() => props.onSelect(item)}
      {...props.nav}
    />
  );
}

/**
 * Continue Watching tile: always a 16:9 still. Episodes show their still with the show as the
 * title; movies use their backdrop so the row stays one shape.
 */
function ResumeTile(props: {
  readonly server: VerifiedServer;
  readonly item: MediaItem;
  readonly onSelect: (item: MediaItem) => void;
  readonly nav: ShelfTileNav;
}) {
  const { item, server } = props;
  const episode = item.type === "episode";
  const image = episode ? (item.thumb ?? item.grandparentArt) : (item.art ?? item.thumb);
  const code = Library.episodeCode(item);
  const sub = episode
    ? [code, item.title].filter(Boolean).join(" · ")
    : item.year === undefined
      ? undefined
      : String(item.year);
  const progress = Library.progress(item);
  return (
    <Tile
      shape={{ kind: "still" }}
      title={episode ? (item.grandparentTitle ?? item.title) : item.title}
      {...(sub ? { subtitle: sub } : {})}
      {...(image ? { imageUrl: Library.imageUrl(server, image, 640, 360) } : {})}
      {...(progress === undefined ? {} : { progress })}
      onSelect={() => props.onSelect(item)}
      {...props.nav}
    />
  );
}

/** A watchlist title: a poster with its year, which may or may not be on this server. */
function WatchlistTile(props: {
  readonly server: VerifiedServer;
  readonly entry: WatchlistEntry;
  readonly onSelect: (entry: WatchlistEntry) => void;
  readonly nav: ShelfTileNav;
}) {
  const { entry, server } = props;
  return (
    <Tile
      shape={{ kind: "poster" }}
      title={entry.title}
      {...(entry.year === undefined ? {} : { subtitle: String(entry.year) })}
      {...(entry.thumb ? { imageUrl: Library.imageUrl(server, entry.thumb, 400, 600) } : {})}
      onSelect={() => props.onSelect(entry)}
      {...props.nav}
    />
  );
}

export function Home(props: {
  readonly catalog: Catalog;
  readonly watchlist: WatchlistState;
  readonly onSelect: (item: MediaItem) => void;
  readonly onSelectWatchlist: (entry: WatchlistEntry) => void;
  readonly onPlay: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
  readonly onTune: (channel: Channel) => void;
  readonly onOpenLibrary: (kind: MediaKind) => void;
}) {
  const { server, libraries, channels, continueWatching } = props.catalog;
  const feature = Feature.of(props.catalog);
  const resume = Feature.resumeShelf(continueWatching, feature);
  const watchlist = props.watchlist.kind === "Known" ? props.watchlist.entries : [];
  return (
    <main className="web-home">
      {feature ? (
        <Hero
          title={feature.title}
          meta={feature.meta}
          {...(feature.item.summary ? { synopsis: feature.item.summary } : {})}
          {...(feature.art
            ? { backdropUrl: Library.imageUrl(server, feature.art, 1920, 1080) }
            : {})}
          primary={{ label: feature.action, onPress: () => props.onPlay(feature.item) }}
          secondary={{
            label: "Watch Together",
            onPress: () => props.onWatchTogether(feature.item),
          }}
        />
      ) : null}
      {resume.length > 0 ? (
        <Shelf
          id="shelf-continue-watching"
          title="Continue Watching"
          items={resume}
          itemKey={(i) => i.ratingKey}
          renderTile={(item, nav) => (
            <ResumeTile server={server} item={item} onSelect={props.onSelect} nav={nav} />
          )}
        />
      ) : null}
      {watchlist.length > 0 ? (
        <Shelf
          id="shelf-watchlist"
          title="Watchlist"
          subtitle="Plex Discover"
          items={watchlist}
          itemKey={(entry) => entry.ratingKey}
          renderTile={(entry, nav) => (
            <WatchlistTile
              server={server}
              entry={entry}
              onSelect={props.onSelectWatchlist}
              nav={nav}
            />
          )}
        />
      ) : null}
      {libraries.map((library) => {
        const items = library.items.filter((i) => shelfTypes[library.kind].includes(i.type));
        if (items.length === 0) return null;
        return (
          <Shelf
            key={library.section.key}
            id={`shelf-${library.section.key}`}
            title={library.section.title || MediaKind.label(library.kind)}
            subtitle={server.name}
            items={items}
            itemKey={(i) => i.ratingKey}
            renderTile={(item, nav) => (
              <ItemTile
                server={server}
                item={item}
                channels={channels}
                onSelect={props.onSelect}
                nav={nav}
              />
            )}
            onSeeAll={() => props.onOpenLibrary(library.kind)}
          />
        );
      })}
      {channels.length > 0 && !libraries.some((l) => l.kind === "liveTv" && l.items.length > 0) ? (
        <Shelf
          id="shelf-live-tv"
          title="Live TV"
          subtitle={server.name}
          items={channels}
          itemKey={(ch) => ch.id}
          renderTile={(ch, nav) => (
            <ChannelTile server={server} channel={ch} onTune={props.onTune} nav={nav} />
          )}
          onSeeAll={() => props.onOpenLibrary("liveTv")}
        />
      ) : null}
    </main>
  );
}

/** A tunable channel card; tuning starts playback directly. */
export function ChannelTile(props: {
  readonly server: VerifiedServer;
  readonly channel: Channel;
  readonly onTune: (channel: Channel) => void;
  readonly nav?: ShelfTileNav;
}) {
  const { channel: ch, server } = props;
  return (
    <Tile
      shape={{ kind: "channel", badge: ch.vcn ?? ch.callSign ?? "TV", live: true }}
      title={ch.title}
      {...(ch.callSign && ch.callSign !== ch.title ? { subtitle: ch.callSign } : {})}
      {...(ch.thumb ? { imageUrl: Library.imageUrl(server, ch.thumb, 640, 360) } : {})}
      onSelect={() => props.onTune(ch)}
      {...props.nav}
    />
  );
}

/**
 * Neutral stand-in for Home while a verified sign-in loads its first catalog: the hero and shelf
 * proportions only, no text or controls, so it is correct whatever the server turns out to hold.
 */
export function HomeSkeleton(props: { readonly label: string }) {
  const tiles = Array.from({ length: 8 }, (_, i) => i);
  return (
    <main className="web-home web-skeleton" aria-busy="true">
      <p className="mpx-visually-hidden" role="status">
        {props.label}
      </p>
      <div className="web-skeleton__hero" aria-hidden="true">
        <span className="web-skeleton__line" data-size="title" />
        <span className="web-skeleton__line" />
        <span className="web-skeleton__line" data-size="short" />
      </div>
      {["poster", "still"].map((shape) => (
        <div key={shape} className="web-skeleton__shelf" aria-hidden="true">
          <span className="web-skeleton__line" data-size="heading" />
          <div className="web-skeleton__row">
            {tiles.map((i) => (
              <span key={i} className="web-skeleton__tile" data-shape={shape} />
            ))}
          </div>
        </div>
      ))}
    </main>
  );
}
