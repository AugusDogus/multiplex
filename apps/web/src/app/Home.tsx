import type { VerifiedServer } from "../client/discovery";
import { type Channel, Library, MediaKind, type MediaItem } from "../client/library";
import { Hero, Shelf, type ShelfTileNav, Tile, type TileShape } from "../components/ui";

export type Catalog = {
  readonly server: VerifiedServer;
  readonly libraries: readonly Library[];
  readonly channels: readonly Channel[];
  readonly continueWatching: readonly MediaItem[];
};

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
  if (item.year !== undefined) return String(item.year);
  return undefined;
}

export const canWatchTogether = (item: MediaItem) =>
  Library.isPlayable(item) && ["movie", "episode", "channel", "clip"].includes(item.type);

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

export function Home(props: {
  readonly catalog: Catalog;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
  readonly onTune: (channel: Channel) => void;
  readonly onSeeAll: (library: Library) => void;
}) {
  const { server, libraries, channels, continueWatching } = props.catalog;
  const featured = libraries.flatMap((l) => l.items).find(canWatchTogether);
  return (
    <main className="web-home">
      {featured ? (
        <Hero
          title={featured.title}
          meta={[
            featured.year,
            featured.duration ? `${Math.round(featured.duration / 60000)} min` : undefined,
          ].flatMap((v) => (v === undefined ? [] : [String(v)]))}
          {...(featured.summary ? { synopsis: featured.summary } : {})}
          {...(featured.art || featured.thumb
            ? {
                backdropUrl: Library.imageUrl(
                  server,
                  featured.art ?? featured.thumb ?? "",
                  1920,
                  1080,
                ),
              }
            : {})}
          primary={{ label: "▶ Play", onPress: () => props.onPlay(featured) }}
          secondary={{ label: "Watch Together", onPress: () => props.onWatchTogether(featured) }}
        />
      ) : null}
      {continueWatching.length > 0 ? (
        <Shelf
          id="shelf-continue-watching"
          title="Continue Watching"
          items={continueWatching}
          itemKey={(i) => i.ratingKey}
          renderTile={(item, nav) => (
            <ResumeTile server={server} item={item} onSelect={props.onSelect} nav={nav} />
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
            {...(library.kind === "liveTv" ? {} : { onSeeAll: () => props.onSeeAll(library) })}
          />
        );
      })}
      {channels.length > 0 && !libraries.some((l) => l.kind === "liveTv" && l.items.length > 0) ? (
        <Shelf
          id="shelf-live-tv"
          title="Live TV"
          items={channels}
          itemKey={(ch) => ch.id}
          renderTile={(ch, nav) => (
            <Tile
              shape={{ kind: "channel", badge: ch.vcn ?? ch.callSign ?? "TV", live: true }}
              title={ch.title}
              {...(ch.callSign && ch.callSign !== ch.title ? { subtitle: ch.callSign } : {})}
              {...(ch.thumb ? { imageUrl: Library.imageUrl(server, ch.thumb, 640, 360) } : {})}
              onSelect={() => props.onTune(ch)}
              {...nav}
            />
          )}
        />
      ) : null}
    </main>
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
