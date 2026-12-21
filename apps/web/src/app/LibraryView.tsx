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
import { type PinAction, SidebarPins } from "../client/pinnedSources";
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

const drawable = (library: Library) => shownIn(library, library.items).length > 0;

/** The Library page an address names: a kind (or the first tab), or one section by key. */
export type LibraryRoute = Extract<Route, { readonly kind: "Library" | "Section" }>;

/** One Library tab: a real library section by its own title, or the Live TV guide. */
export type LibraryTab =
  | { readonly kind: "Section"; readonly library: Library; readonly pinned: boolean }
  | { readonly kind: "LiveTv" };

const sectionTitle = (library: Library) => library.section.title || MediaKind.label(library.kind);

export const LibraryTabs = {
  /**
   * The kinds this server has something to show for, in tab order: a section with items it can
   * draw, or a Live TV guide with channels. Empty sections never get a tab.
   */
  available: (catalog: Catalog): readonly MediaKind[] =>
    tabOrder.filter(
      (kind) =>
        catalog.libraries.some((l) => l.kind === kind && drawable(l)) ||
        (kind === "liveTv" && catalog.channels.length > 0),
    ),

  /** Sections of this server the account has pinned, in the account's pin order. */
  pinned: (catalog: Catalog): readonly Library[] =>
    catalog.pinned.flatMap((pin) => {
      const library = catalog.libraries.find(
        (l) =>
          drawable(l) &&
          SidebarPins.isSection(pin, catalog.server.machineIdentifier, l.section.key),
      );
      return library === undefined ? [] : [library];
    }),

  /**
   * Every section with something to draw, each its own tab under its own title: pinned ones
   * first in pin order, then the rest in shared kind order (Live TV in its place).
   */
  of: (catalog: Catalog): readonly LibraryTab[] => {
    const pinned = LibraryTabs.pinned(catalog);
    const rest = tabOrder.flatMap((kind): readonly LibraryTab[] =>
      kind === "liveTv"
        ? catalog.channels.length > 0
          ? [{ kind: "LiveTv" }]
          : []
        : catalog.libraries
            .filter((l) => l.kind === kind && drawable(l) && !pinned.includes(l))
            .map((library) => ({ kind: "Section", library, pinned: false })),
    );
    return [
      ...pinned.map((library): LibraryTab => ({ kind: "Section", library, pinned: true })),
      ...rest,
    ];
  },

  /**
   * The tab to show: the section asked for, else the first of the kind asked for, else the
   * first tab the server has.
   */
  select: (tabs: readonly LibraryTab[], route: LibraryRoute): LibraryTab | undefined => {
    const wanted =
      route.kind === "Section"
        ? tabs.find((t) => t.kind === "Section" && t.library.section.key === route.sectionKey)
        : route.media === null
          ? undefined
          : tabs.find((t) =>
              t.kind === "LiveTv" ? route.media === "liveTv" : t.library.kind === route.media,
            );
    return wanted ?? tabs[0];
  },

  /** Whether the server has a tab for section `sectionKey`. */
  has: (catalog: Catalog, sectionKey: string) =>
    LibraryTabs.of(catalog).some(
      (t) => t.kind === "Section" && t.library.section.key === sectionKey,
    ),

  route: (tab: LibraryTab): LibraryRoute =>
    tab.kind === "LiveTv"
      ? { kind: "Library", media: "liveTv" }
      : { kind: "Section", sectionKey: tab.library.section.key },

  /** A section's own Plex title, else its kind. */
  title: sectionTitle,

  label: (tab: LibraryTab) =>
    tab.kind === "LiveTv" ? MediaKind.label("liveTv") : sectionTitle(tab.library),

  /**
   * How many items a section grid holds: those it shows, plus pages not loaded yet. Loaded items
   * the grid cannot draw are left out, so a fully loaded grid counts exactly what is on screen.
   */
  count: (loaded: number, shown: number, totalSize: number) =>
    Math.max(shown, totalSize - (loaded - shown)),
} as const;

const tabId = (tab: LibraryTab) =>
  tab.kind === "LiveTv" ? "live-tv" : `section-${tab.library.section.key}`;

/** A pin change syncing to plex.tv; only one runs at a time. */
export type PinSaving =
  | { readonly kind: "Idle" }
  | { readonly kind: "Saving"; readonly sectionKey: string };

/**
 * The Library destination: a sliding-underline tab per library section the server has (pinned
 * ones first, under their own titles) plus Live TV, over a responsive grid of that section.
 */
export function LibraryView(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly route: LibraryRoute;
  readonly pinSaving: PinSaving;
  readonly onTab: (tab: LibraryTab) => void;
  readonly onTogglePin: (library: Library, action: PinAction) => void;
  readonly onSelect: (item: MediaItem) => void;
  readonly onTune: (channel: Channel) => void;
}) {
  const { catalog } = props;
  const tabs = useMemo(() => LibraryTabs.of(catalog), [catalog]);
  const current = LibraryTabs.select(tabs, props.route);
  const [sort, setSort] = useState<LibrarySort>("addedAt:desc");

  return (
    <main className="web-library">
      <header className="web-library__header">
        <h1 className="web-library__title">Library</h1>
      </header>
      <div className="web-library__bar">
        <TabBar tabs={tabs} current={current} onTab={props.onTab} />
        {current?.kind === "Section" ? (
          <div className="web-library__actions">
            <PinButton tab={current} saving={props.pinSaving} onToggle={props.onTogglePin} />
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
          </div>
        ) : null}
      </div>
      {current === undefined ? (
        <p className="web-muted">
          {catalog.server.name} has no movie, TV, music, Live TV or photo libraries yet. Add one in
          Plex and it shows up here.
        </p>
      ) : current.kind === "LiveTv" ? (
        <ul className="web-grid" data-shape="channel" aria-label="Live TV channels">
          {catalog.channels.map((channel) => (
            <li key={channel.id}>
              <ChannelTile server={catalog.server} channel={channel} onTune={props.onTune} />
            </li>
          ))}
        </ul>
      ) : (
        <SectionGrid
          key={`${catalog.server.machineIdentifier}-${current.library.section.key}-${sort}`}
          client={props.client}
          catalog={catalog}
          library={current.library}
          sort={sort}
          onSelect={props.onSelect}
        />
      )}
    </main>
  );
}

/** Pins or unpins the shown section in the account's synced Plex sidebar and the top bar. */
function PinButton(props: {
  readonly tab: Extract<LibraryTab, { readonly kind: "Section" }>;
  readonly saving: PinSaving;
  readonly onToggle: (library: Library, action: PinAction) => void;
}) {
  const { library, pinned } = props.tab;
  const title = sectionTitle(library);
  const busy = props.saving.kind === "Saving" && props.saving.sectionKey === library.section.key;
  return (
    <button
      type="button"
      className="mpx-button web-library__pin"
      data-variant="ghost"
      aria-label={pinned ? `Unpin ${title} from the top bar` : `Pin ${title} to the top bar`}
      aria-busy={busy}
      disabled={props.saving.kind === "Saving"}
      onClick={() => props.onToggle(library, pinned ? "unpin" : "pin")}
    >
      <PlayerIcon name="pin" small />
      {pinned ? "Unpin" : "Pin"}
    </button>
  );
}

type Indicator = { readonly left: number; readonly width: number };

/** Text tabs with one underline that slides to the current tab; each tab is a real link. */
function TabBar(props: {
  readonly tabs: readonly LibraryTab[];
  readonly current: LibraryTab | undefined;
  readonly onTab: (tab: LibraryTab) => void;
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
  }, [props.current, props.tabs]);

  const currentId = props.current === undefined ? undefined : tabId(props.current);
  return (
    <nav className="web-tabbar" aria-label="Library sections" ref={nav}>
      {props.tabs.map((tab) => (
        <a
          key={tabId(tab)}
          className="web-tabbar__tab"
          href={Route.format(LibraryTabs.route(tab))}
          aria-current={tabId(tab) === currentId ? "page" : undefined}
          onClick={(event) => InAppLink.follow(event, () => props.onTab(tab))}
        >
          {LibraryTabs.label(tab)}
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

/** Every item in one section, paged with "Load more". */
function SectionGrid(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly library: Library;
  readonly sort: LibrarySort;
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
  const title = sectionTitle(library);
  const more = browse.kind === "Loaded" && browse.items.length < browse.totalSize;

  return (
    <section className="web-library__section" aria-label={title}>
      <div className="web-library__section-header">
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
