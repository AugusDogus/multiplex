import { Skelly } from "use-skelly/react";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import { type Channel, Library, MediaKind, type MediaItem } from "../client/library";
import type { PinnedSource } from "../client/pinnedSources";
import type { WatchlistEntry } from "../client/watchlist";
import {
  Hero,
  MultiplexLogo,
  Shelf,
  type ShelfTileNav,
  Tile,
  type TileShape,
} from "../components/ui";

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
    <Skelly name="multiplex-home" loading={false} visual="shimmer">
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
        {channels.length > 0 &&
        !libraries.some((l) => l.kind === "liveTv" && l.items.length > 0) ? (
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
    </Skelly>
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

const skellyStills = Array.from({ length: 6 }, (_, i) => ({
  id: `s${i}`,
  title: i % 2 === 0 ? "Featured Title" : "Continue Watching",
  subtitle: i % 2 === 0 ? "S1 · E1 · Episode" : "2024",
}));
const skellyPosters = Array.from({ length: 8 }, (_, i) => ({
  id: `p${i}`,
  title: i % 2 === 0 ? "Library Title" : "Featured Movie",
  subtitle: "2024",
}));

/**
 * First-load Home screen powered by `use-skelly`. Wraps the exact same floating Header, Hero
 * (with action pills), 16:9 Continue Watching shelf, and portrait shelf as the real Home view so
 * first visits paint a matching shimmer and subsequent visits replay the user's learned DOM.
 */
export function HomeSkelly(props: { readonly label: string }) {
  return (
    <div className="web-shell" aria-busy="true">
      <p className="mpx-visually-hidden" role="status">
        {props.label}
      </p>
      <header className="web-header" data-surface="Hero">
        <div className="web-header__start">
          <span className="web-brand">
            <MultiplexLogo />
            <span className="web-brand__word">Multiplex</span>
          </span>
        </div>
        <Skelly
          name="multiplex-header-nav"
          className="web-header__center-slot"
          loading
          visual="shimmer"
        >
          <nav className="web-nav" aria-hidden="true">
            <span className="web-nav__item">Home</span>
            <span className="web-nav__item">Movies</span>
            <span className="web-nav__item">TV Shows</span>
            <span className="web-nav__item">Library</span>
            <span className="web-nav__item">Rooms</span>
          </nav>
        </Skelly>
        <Skelly
          name="multiplex-header-actions"
          className="web-header__end-slot"
          loading
          visual="shimmer"
        >
          <div className="web-header__actions" aria-hidden="true">
            <span className="web-search-trigger">Search</span>
            <span className="web-account__pill">Plex Server</span>
          </div>
        </Skelly>
      </header>
      <Skelly name="multiplex-home" loading visual="shimmer">
        <main className="web-home" aria-hidden="true">
          <Hero
            title="Featured Title"
            meta={["S1 · E1", "45m left"]}
            synopsis="Loading your featured title and library shelves from your Plex Media Server."
            primary={{ label: "Resume", onPress: () => {} }}
            secondary={{ label: "Watch Together", onPress: () => {} }}
          />
          <Shelf
            id="skelly-continue-watching"
            title="Continue Watching"
            items={skellyStills}
            itemKey={(i) => i.id}
            renderTile={(item, nav) => (
              <Tile
                shape={{ kind: "still" }}
                title={item.title}
                subtitle={item.subtitle}
                imageUrl="data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7"
                progress={0.4}
                onSelect={() => {}}
                {...nav}
              />
            )}
          />
          <Shelf
            id="skelly-library"
            title="Watchlist"
            subtitle="Plex Discover"
            items={skellyPosters}
            itemKey={(i) => i.id}
            renderTile={(item, nav) => (
              <Tile
                shape={{ kind: "poster" }}
                title={item.title}
                subtitle={item.subtitle}
                imageUrl="data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7"
                onSelect={() => {}}
                {...nav}
              />
            )}
          />
        </main>
      </Skelly>
    </div>
  );
}
