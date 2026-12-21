import { Skelly } from "use-skelly/react";
import { GridSkelly } from "./Loading";
import { Effect, Result } from "effect";
import { useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
import { Format } from "../client/format";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import {
  type Channel,
  type Collection,
  Library,
  LibrarySort,
  MediaKind,
  type MediaItem,
  type SectionHub,
} from "../client/library";
import { type PinAction, SidebarPins } from "../client/pinnedSources";
import { type Playlist, Playlists } from "../client/playlists";
import { PlayerIcon, Shelf, type ShelfTileNav, Tile } from "../components/ui";
import { type Catalog, ChannelTile, ItemTile, shelfTypes } from "./Home";
import { InAppLink } from "./inAppLink";
import { Route } from "./router";
import { describe, runResult } from "./run";

const pageSize = 60;

/** Tab order shared with iOS, Android and Desktop. */
const tabOrder: readonly MediaKind[] = ["movies", "tv", "music", "liveTv", "photos"];

/** Grid cell shape per kind: posters for film and TV, squares for albums, cards otherwise. */
type GridShape = "poster" | "square" | "channel" | "photo";
const gridShape: Record<MediaKind, GridShape> = {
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
        <SectionBrowser
          key={`${catalog.server.machineIdentifier}-${current.library.section.key}`}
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

/** What else a section offers besides its grid: its hubs, collections and playlists. */
export type SectionExtras = {
  readonly hubs: readonly SectionHub[];
  readonly collections: readonly Collection[];
  readonly playlists: readonly Playlist[];
};

const noExtras: SectionExtras = { hubs: [], collections: [], playlists: [] };

/** A collection or playlist opened from a section's shelves, shown in place of the grid. */
export type OpenList =
  | { readonly kind: "Collection"; readonly collection: Collection }
  | { readonly kind: "Playlist"; readonly playlist: Playlist };

/** A list whose failure is an empty list. */
const soft = <A,>(effect: Effect.Effect<readonly A[], unknown>) =>
  Effect.result(effect).pipe(Effect.map((r) => Result.getOrElse(r, (): readonly A[] => [])));

/**
 * Hubs, collections and playlists are extras: each loads on its own and any that fail or come
 * back empty simply do not show, so the section grid is never held up or replaced by an error.
 */
function loadExtras(
  client: WebClient,
  server: VerifiedServer,
  sectionKey: string,
  kind: MediaKind,
) {
  return Effect.all(
    {
      hubs: soft(client.sectionHubs(server, sectionKey)),
      collections: soft(client.collections(server, sectionKey)),
      playlists: soft(
        client
          .playlists(server, sectionKey)
          .pipe(Effect.map((playlists) => Playlists.ofKind(playlists, kind))),
      ),
    },
    { concurrency: 3 },
  );
}

/** One section: its extras over the full grid, or one opened collection or playlist. */
function SectionBrowser(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly library: Library;
  readonly sort: LibrarySort;
  readonly onSelect: (item: MediaItem) => void;
}) {
  const { client, catalog, library, sort } = props;
  const [extras, setExtras] = useState<SectionExtras>(noExtras);
  const [open, setOpen] = useState<OpenList | null>(null);

  useEffect(() => {
    let cancelled = false;
    void Effect.runPromise(
      loadExtras(client, catalog.server, library.section.key, library.kind),
    ).then((loaded) => {
      if (!cancelled) setExtras(loaded);
    });
    return () => {
      cancelled = true;
    };
  }, [client, catalog.server, library.section.key, library.kind]);

  if (open !== null)
    return (
      <ListView
        client={client}
        catalog={catalog}
        list={open}
        shape={listShape(open, library)}
        onBack={() => setOpen(null)}
        onDeleted={(deleted) => {
          setExtras((now) => ({
            ...now,
            playlists: now.playlists.filter((p) => p.ratingKey !== deleted.ratingKey),
          }));
          setOpen(null);
        }}
        onSelect={props.onSelect}
      />
    );
  return (
    <>
      <SectionShelves
        catalog={catalog}
        extras={extras}
        onSelect={props.onSelect}
        onOpen={setOpen}
      />
      <SectionGrid
        key={sort}
        client={client}
        catalog={catalog}
        library={library}
        sort={sort}
        onSelect={props.onSelect}
      />
    </>
  );
}

const listTitle = (list: OpenList) =>
  list.kind === "Collection" ? list.collection.title : list.playlist.title;

/** Grid cells for an opened list: a collection takes its section's shape, a playlist its type's. */
const listShape = (list: OpenList, library: Library) =>
  list.kind === "Collection"
    ? gridShape[library.kind]
    : ({ video: "poster", audio: "square", photo: "photo" } as const)[list.playlist.playlistType];

/** Collection and playlist tiles: their own artwork, and how many items they hold. */
function ListTile(props: {
  readonly server: VerifiedServer;
  readonly title: string;
  readonly count: number | undefined;
  readonly image: string | undefined;
  readonly onSelect: () => void;
  readonly nav: ShelfTileNav;
}) {
  return (
    <Tile
      shape={{ kind: "poster" }}
      title={props.title}
      {...(props.count === undefined ? {} : { subtitle: Format.itemCount(props.count) })}
      {...(props.image ? { imageUrl: Library.imageUrl(props.server, props.image, 400, 600) } : {})}
      onSelect={props.onSelect}
      {...props.nav}
    />
  );
}

/** A section's hubs, then its collections and playlists, each as a shelf when it has anything. */
export function SectionShelves(props: {
  readonly catalog: Catalog;
  readonly extras: SectionExtras;
  readonly onSelect: (item: MediaItem) => void;
  readonly onOpen: (list: OpenList) => void;
}) {
  const { catalog, extras } = props;
  const { server } = catalog;
  if (extras.hubs.length + extras.collections.length + extras.playlists.length === 0) return null;
  return (
    <div className="web-library__shelves">
      {extras.hubs.map((hub) => (
        <Shelf
          key={hub.id}
          id={`hub-${hub.id}`}
          title={hub.title}
          items={hub.items}
          itemKey={(i) => i.ratingKey}
          renderTile={(item, nav) => (
            <ItemTile
              server={server}
              item={item}
              channels={catalog.channels}
              onSelect={props.onSelect}
              nav={nav}
            />
          )}
        />
      ))}
      {extras.collections.length > 0 ? (
        <Shelf
          id="shelf-collections"
          title="Collections"
          items={extras.collections}
          itemKey={(c) => c.ratingKey}
          renderTile={(collection, nav) => (
            <ListTile
              server={server}
              title={collection.title}
              count={collection.childCount}
              image={collection.thumb}
              onSelect={() => props.onOpen({ kind: "Collection", collection })}
              nav={nav}
            />
          )}
        />
      ) : null}
      {extras.playlists.length > 0 ? (
        <Shelf
          id="shelf-playlists"
          title="Playlists"
          items={extras.playlists}
          itemKey={(p) => p.ratingKey}
          renderTile={(playlist, nav) => (
            <ListTile
              server={server}
              title={playlist.title}
              count={playlist.leafCount}
              image={playlist.composite ?? playlist.thumb}
              onSelect={() => props.onOpen({ kind: "Playlist", playlist })}
              nav={nav}
            />
          )}
        />
      ) : null}
    </div>
  );
}

type ListItems =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
  | { readonly kind: "Loaded"; readonly items: readonly MediaItem[] };

type Deleting =
  | { readonly kind: "Idle" }
  | { readonly kind: "Confirming" }
  | { readonly kind: "Deleting" }
  | { readonly kind: "Failed"; readonly message: string };

/** One collection's or playlist's items as a grid; playlists can be deleted from here. */
function ListView(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly list: OpenList;
  readonly shape: GridShape;
  readonly onBack: () => void;
  readonly onDeleted: (playlist: Playlist) => void;
  readonly onSelect: (item: MediaItem) => void;
}) {
  const { client, catalog, list } = props;
  const [items, setItems] = useState<ListItems>({ kind: "Loading" });
  const [attempt, setAttempt] = useState(0);
  const [deleting, setDeleting] = useState<Deleting>({ kind: "Idle" });
  const ratingKey =
    list.kind === "Collection" ? list.collection.ratingKey : list.playlist.ratingKey;

  useEffect(() => {
    let cancelled = false;
    setItems({ kind: "Loading" });
    runResult(
      list.kind === "Collection"
        ? client.collectionItems(catalog.server, ratingKey)
        : client.playlistItems(catalog.server, ratingKey),
    ).then((result) => {
      if (cancelled) return;
      setItems(
        Result.isSuccess(result)
          ? { kind: "Loaded", items: result.success }
          : { kind: "Failed", message: describe(result.failure) },
      );
    });
    return () => {
      cancelled = true;
    };
  }, [client, catalog.server, list.kind, ratingKey, attempt]);

  async function remove(playlist: Playlist) {
    setDeleting({ kind: "Deleting" });
    const result = await runResult(client.deletePlaylist(catalog.server, playlist));
    if (Result.isSuccess(result)) return props.onDeleted(playlist);
    setDeleting({
      kind: "Failed",
      message: `${describe(result.failure)} "${playlist.title}" is still on ${catalog.server.name}.`,
    });
  }

  return (
    <ListBody
      catalog={catalog}
      list={list}
      shape={props.shape}
      items={items}
      deleting={deleting}
      onBack={props.onBack}
      onRetry={() => setAttempt((a) => a + 1)}
      onDelete={(playlist) =>
        deleting.kind === "Confirming" ? void remove(playlist) : setDeleting({ kind: "Confirming" })
      }
      onCancelDelete={() => setDeleting({ kind: "Idle" })}
      onSelect={props.onSelect}
    />
  );
}

/** What an opened collection or playlist shows for its load and delete state. */
export function ListBody(props: {
  readonly catalog: Catalog;
  readonly list: OpenList;
  readonly shape: GridShape;
  readonly items: ListItems;
  readonly deleting: Deleting;
  readonly onBack: () => void;
  readonly onRetry: () => void;
  readonly onDelete: (playlist: Playlist) => void;
  readonly onCancelDelete: () => void;
  readonly onSelect: (item: MediaItem) => void;
}) {
  const { catalog, list, items, deleting } = props;
  const title = listTitle(list);
  return (
    <section className="web-library__section" aria-label={title}>
      <div className="web-library__list-header">
        <button type="button" className="mpx-button" data-variant="ghost" onClick={props.onBack}>
          ‹ All items
        </button>
        <h2 className="web-subtitle">{title}</h2>
        {items.kind === "Loaded" ? (
          <span className="web-library__count">{Format.itemCount(items.items.length)}</span>
        ) : null}
        {list.kind === "Playlist" ? (
          <span className="web-actions">
            <button
              type="button"
              className="mpx-button"
              data-variant={deleting.kind === "Confirming" ? "primary" : "ghost"}
              disabled={deleting.kind === "Deleting"}
              onClick={() => props.onDelete(list.playlist)}
            >
              {deleting.kind === "Confirming" ? `Delete "${title}"` : "Delete playlist"}
            </button>
            {deleting.kind === "Confirming" ? (
              <button
                type="button"
                className="mpx-button"
                data-variant="ghost"
                onClick={props.onCancelDelete}
              >
                Keep
              </button>
            ) : null}
          </span>
        ) : null}
      </div>
      {deleting.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {deleting.message}
        </p>
      ) : null}
      {items.kind === "Loading" ? (
        <GridSkelly name="multiplex-curated-grid" shape={props.shape} label={`Loading ${title}`} />
      ) : items.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          Could not load {title}: {items.message}{" "}
          <button type="button" className="mpx-button" data-variant="ghost" onClick={props.onRetry}>
            Retry
          </button>
        </p>
      ) : items.items.length === 0 ? (
        <p className="web-muted">{title} is empty.</p>
      ) : (
        <Skelly name="multiplex-curated-grid" loading={false} visual="shimmer">
          <ul className="web-grid" data-shape={props.shape} aria-label={`${title} items`}>
            {items.items.map((item) => (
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
        </Skelly>
      )}
    </section>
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
        <GridSkelly
          name="multiplex-library-grid"
          shape={
            library.kind === "music" ? "square" : library.kind === "photos" ? "photo" : "poster"
          }
          label={`Loading ${title}`}
        />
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
