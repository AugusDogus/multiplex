import { Result } from "effect";
import { useEffect, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { type Channel, Library, MediaKind, type MediaItem } from "../client/library";
import { Hero, Shelf, Tile, type TileShape } from "../components/ui";
import { describe, runResult } from "./run";

export type Catalog = {
  readonly server: VerifiedServer;
  readonly libraries: readonly Library[];
  readonly channels: readonly Channel[];
};

/** Which item types a kind's shelf shows; containers (seasons, albums) open from their parent. */
const shelfTypes: Record<MediaKind, readonly string[]> = {
  movies: ["movie"],
  tv: ["show"],
  liveTv: ["channel"],
  music: ["artist", "album"],
  photos: ["photoalbum", "photo"],
};

export function tileShape(item: MediaItem, channels: readonly Channel[]): TileShape {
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

function ItemTile(props: {
  readonly server: VerifiedServer;
  readonly item: MediaItem;
  readonly channels: readonly Channel[];
  readonly onSelect: (item: MediaItem) => void;
  readonly nav?: {
    readonly index: number;
    readonly tabIndex: number;
    readonly onFocus: () => void;
  };
}) {
  const { item, server } = props;
  const shape = tileShape(item, props.channels);
  const wide = shape.kind === "still" || shape.kind === "channel";
  const sub = subtitle(item);
  return (
    <Tile
      shape={shape}
      title={item.title}
      {...(sub ? { subtitle: sub } : {})}
      {...(item.thumb
        ? { imageUrl: Library.imageUrl(server, item.thumb, wide ? 640 : 400, wide ? 360 : 600) }
        : {})}
      {...(item.viewOffset && item.duration ? { progress: item.viewOffset / item.duration } : {})}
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
}) {
  const { server, libraries, channels } = props.catalog;
  const featured = libraries.flatMap((l) => l.items).find(canWatchTogether);
  return (
    <main className="web-home">
      {featured ? (
        <Hero
          overline={`On ${server.name}`}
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
              onSelect={() => {}}
              {...nav}
            />
          )}
        />
      ) : null}
    </main>
  );
}

/** Body of the details sheet: actions for playables, children for containers. */
export function Details(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly item: MediaItem;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
}) {
  const { client, catalog, item } = props;
  const [children, setChildren] = useState<readonly MediaItem[] | string | null>(null);
  const playable = Library.isPlayable(item);

  useEffect(() => {
    if (playable) return;
    let cancelled = false;
    setChildren(null);
    runResult(client.children(catalog.server, item.ratingKey)).then((result) => {
      if (!cancelled)
        setChildren(Result.isSuccess(result) ? result.success : describe(result.failure));
    });
    return () => {
      cancelled = true;
    };
  }, [client, catalog.server, item.ratingKey, playable]);

  return (
    <>
      {item.summary ? <p className="web-muted">{item.summary}</p> : null}
      {playable ? (
        <div className="web-actions">
          <button
            type="button"
            className="mpx-button"
            data-variant="primary"
            onClick={() => props.onPlay(item)}
          >
            ▶ Play
          </button>
          {canWatchTogether(item) ? (
            <button
              type="button"
              className="mpx-button"
              data-variant="secondary"
              onClick={() => props.onWatchTogether(item)}
            >
              Watch Together
            </button>
          ) : null}
        </div>
      ) : null}
      {typeof children === "string" ? (
        <p className="web-notice" role="alert">
          {children}
        </p>
      ) : children === null ? (
        playable ? null : (
          <p className="web-muted">Loading…</p>
        )
      ) : (
        <Shelf
          id={`children-${item.ratingKey}`}
          title={children.length === 1 ? "1 item" : `${children.length} items`}
          items={children}
          itemKey={(i) => i.ratingKey}
          renderTile={(child, nav) => (
            <ItemTile
              server={catalog.server}
              item={child}
              channels={catalog.channels}
              onSelect={props.onSelect}
              nav={nav}
            />
          )}
        />
      )}
    </>
  );
}
