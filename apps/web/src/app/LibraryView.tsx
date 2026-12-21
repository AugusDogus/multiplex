import { Result } from "effect";
import { useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import {
  type Channel,
  type Library,
  LibrarySort,
  MediaKind,
  type MediaItem,
} from "../client/library";
import { PlayerIcon } from "../components/ui";
import { type Catalog, ChannelTile, ItemTile, shelfTypes } from "./Home";
import { InAppLink } from "./inAppLink";
import { Route } from "./router";
import { describe, runResult } from "./run";

const pageSize = 60;

/** Tab order shared with iOS, Android and Desktop. */
const tabOrder: readonly MediaKind[] = ["movies", "tv", "music", "liveTv", "photos"];

/** Grid cell shape per kind: posters for film and TV, squares for albums, cards otherwise. */
const gridShape: Record<MediaKind, "poster" | "square" | "channel" | "photo"> = {
  movies: "poster",
  tv: "poster",
  music: "square",
  liveTv: "channel",
  photos: "photo",
};

/** Items of a library its grid shows; containers (seasons, albums) open from their parent. */
const shownIn = (library: Library, items: readonly MediaItem[]) =>
  items.filter((i) => shelfTypes[library.kind].includes(i.type));

export const LibraryTabs = {
  /**
   * The kinds this server has something to show for, in tab order: a section with items it can
   * draw, or a Live TV guide with channels. Empty sections never get a tab.
   */
  available: (catalog: Catalog): readonly MediaKind[] =>
    tabOrder.filter(
      (kind) =>
        catalog.libraries.some((l) => l.kind === kind && shownIn(l, l.items).length > 0) ||
        (kind === "liveTv" && catalog.channels.length > 0),
    ),

  /**
   * How many items a section grid holds: those it shows, plus pages not loaded yet. Loaded items
   * the grid cannot draw are left out, so a fully loaded grid counts exactly what is on screen.
   */
  count: (loaded: number, shown: number, totalSize: number) =>
    Math.max(shown, totalSize - (loaded - shown)),

  /** The tab to show: the one asked for when the server has it, else the first it has. */
  resolve: (available: readonly MediaKind[], wanted: MediaKind | null): MediaKind | undefined =>
    wanted !== null && available.includes(wanted) ? wanted : available[0],
} as const;

/**
 * The Library destination: a sliding-underline tab per media kind the server has, over a
 * responsive grid of every section of that kind. Matches the iOS and Android Library tab.
 */
export function LibraryView(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly media: MediaKind | null;
  readonly onKind: (kind: MediaKind) => void;
  readonly onSelect: (item: MediaItem) => void;
  readonly onTune: (channel: Channel) => void;
}) {
  const { catalog } = props;
  const available = useMemo(() => LibraryTabs.available(catalog), [catalog]);
  const current = LibraryTabs.resolve(available, props.media);
  const [sort, setSort] = useState<LibrarySort>("addedAt:desc");
  const sections = catalog.libraries.filter(
    (l) => l.kind === current && shownIn(l, l.items).length > 0,
  );
  const guide = current === "liveTv" && catalog.channels.length > 0;

  return (
    <main className="web-library">
      <header className="web-library__header">
        <h1 className="web-library__title">Library</h1>
      </header>
      <div className="web-library__bar">
        <TabBar kinds={available} current={current} onKind={props.onKind} />
        {current !== undefined && !guide ? (
          <label className="web-sort">
            <span className="mpx-visually-hidden">Sort by</span>
            <select
              className="mpx-input"
              value={sort}
              onChange={(e) => {
                const next = LibrarySort.all.find((s) => s === e.target.value);
                if (next) setSort(next);
              }}
            >
              {LibrarySort.all.map((option) => (
                <option key={option} value={option}>
                  {LibrarySort.label(option)}
                </option>
              ))}
            </select>
            <span className="web-sort__chevron" aria-hidden="true">
              <PlayerIcon name="chevronDown" small />
            </span>
          </label>
        ) : null}
      </div>
      {current === undefined ? (
        <p className="web-muted">
          {catalog.server.name} has no movie, TV, music, Live TV or photo libraries yet. Add one in
          Plex and it shows up here.
        </p>
      ) : guide ? (
        <ul className="web-grid" data-shape="channel" aria-label="Live TV channels">
          {catalog.channels.map((channel) => (
            <li key={channel.id}>
              <ChannelTile server={catalog.server} channel={channel} onTune={props.onTune} />
            </li>
          ))}
        </ul>
      ) : (
        sections.map((library) => (
          <SectionGrid
            key={`${catalog.server.machineIdentifier}-${library.section.key}-${sort}`}
            client={props.client}
            catalog={catalog}
            library={library}
            sort={sort}
            titled={sections.length > 1}
            onSelect={props.onSelect}
          />
        ))
      )}
    </main>
  );
}

type Indicator = { readonly left: number; readonly width: number };

/** Text tabs with one underline that slides to the current tab; each tab is a real link. */
function TabBar(props: {
  readonly kinds: readonly MediaKind[];
  readonly current: MediaKind | undefined;
  readonly onKind: (kind: MediaKind) => void;
}) {
  const nav = useRef<HTMLElement>(null);
  const [indicator, setIndicator] = useState<Indicator | null>(null);

  useLayoutEffect(() => {
    const root = nav.current;
    if (!root) return;
    const measure = () => {
      const active = root.querySelector<HTMLElement>('[aria-current="page"]');
      const next = active ? { left: active.offsetLeft, width: active.offsetWidth } : null;
      setIndicator((prev) =>
        prev?.left === next?.left && prev?.width === next?.width ? prev : next,
      );
    };
    measure();
    // Type sizes follow the viewport, so the tabs re-measure whenever the bar resizes.
    const observer = new ResizeObserver(measure);
    observer.observe(root);
    return () => observer.disconnect();
  }, [props.current, props.kinds]);

  return (
    <nav className="web-tabbar" aria-label="Library sections" ref={nav}>
      {props.kinds.map((kind) => (
        <a
          key={kind}
          className="web-tabbar__tab"
          href={Route.format({ kind: "Library", media: kind })}
          aria-current={kind === props.current ? "page" : undefined}
          onClick={(event) => InAppLink.follow(event, () => props.onKind(kind))}
        >
          {MediaKind.label(kind)}
        </a>
      ))}
      {indicator ? (
        <span
          className="web-tabbar__indicator"
          aria-hidden="true"
          style={{
            inlineSize: `${indicator.width}px`,
            transform: `translateX(${indicator.left}px)`,
          }}
        />
      ) : null}
    </nav>
  );
}

type Browse =
  | { readonly kind: "Loading"; readonly items: readonly MediaItem[] }
  | { readonly kind: "Failed"; readonly items: readonly MediaItem[]; readonly message: string }
  | { readonly kind: "Loaded"; readonly items: readonly MediaItem[]; readonly totalSize: number };

/** Every item in one section, paged with "Load more"; titled when a kind has several. */
function SectionGrid(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly library: Library;
  readonly sort: LibrarySort;
  readonly titled: boolean;
  readonly onSelect: (item: MediaItem) => void;
}) {
  const { client, catalog, library, sort } = props;
  const [browse, setBrowse] = useState<Browse>({ kind: "Loading", items: [] });
  const [start, setStart] = useState(0);
  const [attempt, setAttempt] = useState(0);

  useEffect(() => {
    let cancelled = false;
    setBrowse((b) => ({ kind: "Loading", items: start === 0 ? [] : b.items }));
    runResult(
      client.page(catalog.server, library.section.key, { start, size: pageSize, sort }),
    ).then((result) => {
      if (cancelled) return;
      setBrowse((b) => {
        const kept = start === 0 ? [] : b.items;
        if (Result.isFailure(result))
          return { kind: "Failed", items: kept, message: describe(result.failure) };
        const seen = new Set(kept.map((i) => i.ratingKey));
        const fresh = result.success.items.filter((i) => !seen.has(i.ratingKey));
        return { kind: "Loaded", items: [...kept, ...fresh], totalSize: result.success.totalSize };
      });
    });
    return () => {
      cancelled = true;
    };
  }, [client, catalog.server, library.section.key, sort, start, attempt]);

  const shown = shownIn(library, browse.items);
  const title = library.section.title || MediaKind.label(library.kind);
  const more = browse.kind === "Loaded" && browse.items.length < browse.totalSize;

  return (
    <section className="web-library__section" aria-label={title}>
      <div className="web-library__section-header">
        {props.titled ? <h2 className="web-library__section-title">{title}</h2> : null}
        {browse.kind === "Loaded" ? (
          <span className="web-library__count">
            {Format.itemCount(
              LibraryTabs.count(browse.items.length, shown.length, browse.totalSize),
            )}
          </span>
        ) : null}
      </div>
      <ul className="web-grid" data-shape={gridShape[library.kind]} aria-label={`${title} items`}>
        {shown.map((item) => (
          <li key={item.ratingKey}>
            <ItemTile
              server={catalog.server}
              item={item}
              channels={catalog.channels}
              onSelect={props.onSelect}
            />
          </li>
        ))}
      </ul>
      {browse.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          Could not load {title}: {browse.message}{" "}
          <button
            type="button"
            className="mpx-button"
            data-variant="ghost"
            onClick={() => setAttempt((a) => a + 1)}
          >
            Retry
          </button>
        </p>
      ) : null}
      {browse.kind === "Loading" ? (
        <p className="web-muted" role="status">
          Loading {title}…
        </p>
      ) : null}
      {more ? (
        <div className="web-library__more">
          <button
            type="button"
            className="mpx-button"
            data-variant="secondary"
            onClick={() => setStart(browse.items.length)}
          >
            Load more
          </button>
        </div>
      ) : null}
    </section>
  );
}
