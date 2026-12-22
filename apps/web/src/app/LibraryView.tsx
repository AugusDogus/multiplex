import { Effect, Result } from "effect";
import { ArrowDown, ArrowLeft, Check, Pin, PinOff, Trash2 } from "lucide-react";
import { useEffect, useMemo, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import {
  type Channel,
  type Collection,
  type Library,
  LibrarySort,
  MediaKind,
  type MediaItem,
  type SectionHub,
} from "../client/library";
import { type PinAction, type PinnedSource, SidebarPins } from "../client/pinnedSources";
import { type Playlist, Playlists } from "../client/playlists";
import { Badge } from "../components/ui/badge";
import { Button } from "../components/ui/button";
import { Menu, MenuItem, MenuPopup, MenuTrigger } from "../components/ui/menu";
import type { LibraryPivotId } from "../components/v1/LibraryPivotTabs";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard } from "../components/v1/MediaPosterCard";
import { cn } from "../lib/utils";
import { type Catalog, ChannelTile, ItemTile, shelfTypes } from "./Home";
import { InAppLink } from "./inAppLink";
import { GridSkelly } from "./Loading";
import { Route } from "./router";
import { describe, runResult } from "./run";

const pageSize = 60;

const tabOrder: readonly MediaKind[] = ["movies", "tv", "music", "liveTv", "photos"];

type GridShape = "poster" | "square" | "channel" | "photo";
const gridShape: Record<MediaKind, GridShape> = {
  movies: "poster",
  tv: "poster",
  music: "square",
  liveTv: "channel",
  photos: "photo",
};

const shownIn = (library: Library, items: readonly MediaItem[]) =>
  items.filter((i) => shelfTypes[library.kind].includes(i.type));

const drawable = (library: Library) => shownIn(library, library.items).length > 0;

export type LibraryRoute = Extract<Route, { readonly kind: "Library" | "Section" }>;

export type LibraryTab =
  | { readonly kind: "Section"; readonly library: Library; readonly pinned: boolean }
  | { readonly kind: "LiveTv" };

const sectionTitle = (library: Library) => library.section.title || MediaKind.label(library.kind);

export const LibraryTabs = {
  available: (catalog: Catalog): readonly MediaKind[] =>
    tabOrder.filter(
      (kind) =>
        catalog.libraries.some((l) => l.kind === kind && drawable(l)) ||
        (kind === "liveTv" && catalog.channels.length > 0),
    ),

  pinned: (catalog: Catalog): readonly Library[] =>
    catalog.pinned.flatMap((pin) => {
      const library = catalog.libraries.find(
        (l) =>
          drawable(l) &&
          SidebarPins.isSection(pin, catalog.server.machineIdentifier, l.section.key),
      );
      return library === undefined ? [] : [library];
    }),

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

  has: (catalog: Catalog, sectionKey: string) =>
    LibraryTabs.of(catalog).some(
      (t) => t.kind === "Section" && t.library.section.key === sectionKey,
    ),

  route: (tab: LibraryTab): LibraryRoute =>
    tab.kind === "LiveTv"
      ? { kind: "Library", media: "liveTv" }
      : { kind: "Section", sectionKey: tab.library.section.key },

  title: sectionTitle,

  label: (tab: LibraryTab) =>
    tab.kind === "LiveTv" ? MediaKind.label("liveTv") : sectionTitle(tab.library),

  count: (loaded: number, shown: number, totalSize: number) =>
    Math.max(shown, totalSize - (loaded - shown)),
} as const;

const tabId = (tab: LibraryTab) =>
  tab.kind === "LiveTv" ? "live-tv" : `section-${tab.library.section.key}`;

export type PinSaving =
  | { readonly kind: "Idle" }
  /** Section keys repeat across servers, so the whole pin says which library is saving. */
  | { readonly kind: "Saving"; readonly source: PinnedSource };

export function LibraryView(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly route: LibraryRoute;
  readonly pivot?: LibraryPivotId | undefined;
  readonly pinSaving: PinSaving;
  readonly onTab: (tab: LibraryTab) => void;
  readonly onTogglePin: (library: Library, action: PinAction) => void;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay?: ((item: MediaItem) => void) | undefined;
  readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
  readonly onTune: (channel: Channel) => void;
}) {
  const { catalog } = props;
  const tabs = useMemo(() => LibraryTabs.of(catalog), [catalog]);
  const current = LibraryTabs.select(tabs, props.route);
  const [sort, setSort] = useState<LibrarySort>("addedAt:desc");
  const activePivot: LibraryPivotId = props.pivot ?? "library";
  const showStandaloneHeader = props.pivot === undefined;

  return (
    <main className="flex min-w-0 flex-1 flex-col gap-6 px-4 py-6 pb-24 md:px-8 md:pb-10">
      {showStandaloneHeader ? (
        <div className="flex flex-wrap items-center justify-between gap-4">
          <div
            className="hidden flex-wrap items-center gap-2 md:flex"
            role="navigation"
            aria-label="Libraries"
          >
            {tabs.map((tab) => {
              const active = current !== undefined && tabId(tab) === tabId(current);
              return (
                <a
                  key={tabId(tab)}
                  href={Route.format(LibraryTabs.route(tab))}
                  aria-current={active ? "page" : undefined}
                  onClick={(event) => InAppLink.follow(event, () => props.onTab(tab))}
                  className={cn(
                    "rounded-full px-4 py-1.5 text-sm font-medium transition-colors",
                    active
                      ? "bg-primary text-primary-foreground"
                      : "bg-secondary text-secondary-foreground hover:bg-accent",
                  )}
                >
                  {LibraryTabs.label(tab)}
                </a>
              );
            })}
          </div>

          {current?.kind === "Section" ? (
            <div className="ml-auto flex items-center gap-2">
              <PinButton
                tab={current}
                server={catalog.server}
                saving={props.pinSaving}
                onToggle={props.onTogglePin}
              />
              <SortSelect sort={sort} onChange={setSort} />
            </div>
          ) : null}
        </div>
      ) : null}

      {current === undefined ? (
        <p className="text-muted-foreground text-sm">
          {catalog.server.name} has no movie, TV, music, Live TV or photo libraries yet. Add one in
          Plex and it shows up here.
        </p>
      ) : current.kind === "LiveTv" ? (
        <ul
          className="grid grid-cols-[repeat(auto-fill,minmax(min(240px,100%),1fr))] justify-items-center gap-4"
          data-shape="channel"
          aria-label="Live TV channels"
        >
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
          pivot={activePivot}
          showControls={!showStandaloneHeader}
          sort={sort}
          onSortChange={setSort}
          onSelect={props.onSelect}
          onPlay={props.onPlay}
          onWatchTogether={props.onWatchTogether}
        />
      )}
    </main>
  );
}

function SortSelect(props: {
  readonly sort: LibrarySort;
  readonly onChange: (next: LibrarySort) => void;
}) {
  return (
    <Menu>
      <MenuTrigger
        render={
          <button
            type="button"
            aria-label="Sort by"
            className="hover:bg-accent/60 focus-visible:ring-ring -ml-2 inline-flex cursor-pointer items-center gap-1.5 rounded-md px-2 py-1 text-sm font-medium transition-colors outline-none focus-visible:ring-2"
          />
        }
      >
        <ArrowDown className="text-muted-foreground size-4" aria-hidden="true" />
        <span>By {LibrarySort.label(props.sort)}</span>
      </MenuTrigger>
      <MenuPopup align="start">
        {LibrarySort.all.map((option) => (
          <MenuItem
            key={option}
            onClick={() => props.onChange(option)}
            className="flex items-center justify-between gap-4"
          >
            <span>{LibrarySort.label(option)}</span>
            {option === props.sort ? <Check className="size-4" /> : null}
          </MenuItem>
        ))}
      </MenuPopup>
    </Menu>
  );
}

function PinButton(props: {
  readonly tab: Extract<LibraryTab, { readonly kind: "Section" }>;
  readonly server: VerifiedServer;
  readonly saving: PinSaving;
  readonly onToggle: (library: Library, action: PinAction) => void;
}) {
  const { tab, saving } = props;
  const busy = saving.kind === "Saving";
  const savingThis =
    saving.kind === "Saving" &&
    SidebarPins.isSection(saving.source, props.server.machineIdentifier, tab.library.section.key);
  const title = sectionTitle(tab.library);
  const label = tab.pinned ? "Unpin" : "Pin";
  return (
    <Button
      type="button"
      variant="outline"
      size="sm"
      aria-label={tab.pinned ? `Unpin ${title} from the sidebar` : `Pin ${title} to the sidebar`}
      aria-pressed={tab.pinned}
      aria-busy={savingThis ? true : undefined}
      disabled={busy}
      onClick={() => props.onToggle(tab.library, tab.pinned ? "unpin" : "pin")}
    >
      {tab.pinned ? <PinOff className="size-3.5" /> : <Pin className="size-3.5" />}
      {label}
    </Button>
  );
}

export type SectionExtras = {
  readonly hubs: readonly SectionHub[];
  readonly collections: readonly Collection[];
  readonly playlists: readonly Playlist[];
};

const noExtras: SectionExtras = { hubs: [], collections: [], playlists: [] };

export type OpenList =
  | { readonly kind: "Collection"; readonly collection: Collection }
  | { readonly kind: "Playlist"; readonly playlist: Playlist };

const soft = <A,>(effect: Effect.Effect<readonly A[], unknown>) =>
  Effect.result(effect).pipe(Effect.map((r) => Result.getOrElse(r, () => [] as readonly A[])));

function useSectionExtras(client: WebClient, server: VerifiedServer, library: Library) {
  const [extras, setExtras] = useState<SectionExtras>(noExtras);
  const [loading, setLoading] = useState(true);
  const sectionKey = library.section.key;
  const kind = library.kind;

  useEffect(() => {
    let cancelled = false;
    setExtras(noExtras);
    setLoading(true);
    runResult(
      Effect.all(
        [
          soft(client.sectionHubs(server, sectionKey)),
          soft(client.collections(server, sectionKey)),
          soft(client.playlists(server)),
        ],
        { concurrency: 3 },
      ),
    ).then((result) => {
      if (cancelled) return;
      if (Result.isFailure(result)) {
        setLoading(false);
        return;
      }
      const [hubs, collections, allPlaylists] = result.success;
      const playlistType = Playlists.forKind(kind);
      const playlists =
        playlistType === undefined
          ? []
          : allPlaylists.filter((p) => p.playlistType === playlistType);
      setExtras({ hubs, collections, playlists });
      setLoading(false);
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, sectionKey, kind]);

  const removePlaylist = (playlist: Playlist) =>
    setExtras((now) => ({
      ...now,
      playlists: now.playlists.filter((p) => p.ratingKey !== playlist.ratingKey),
    }));

  return { extras, loading, removePlaylist };
}

type GridState =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
  | {
      readonly kind: "Loaded";
      readonly items: readonly MediaItem[];
      readonly totalSize: number;
      readonly loadingMore: boolean;
      readonly moreError: string | null;
    };

function SectionBrowser(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly library: Library;
  readonly pivot: LibraryPivotId;
  readonly showControls: boolean;
  readonly sort: LibrarySort;
  readonly onSortChange: (next: LibrarySort) => void;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay?: ((item: MediaItem) => void) | undefined;
  readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
}) {
  const { client, catalog, library, pivot, showControls, sort } = props;
  const {
    extras,
    loading: extrasLoading,
    removePlaylist,
  } = useSectionExtras(client, catalog.server, library);
  const [openList, setOpenList] = useState<OpenList | null>(null);
  const [attempt, setAttempt] = useState(0);
  const [state, setState] = useState<GridState>(() => ({
    kind: "Loaded",
    items: library.items,
    totalSize: library.items.length,
    loadingMore: false,
    moreError: null,
  }));

  const shape = gridShape[library.kind];

  useEffect(() => {
    setOpenList(null);
  }, [pivot]);

  useEffect(() => {
    let cancelled = false;
    if (sort !== "addedAt:desc" || attempt > 0) setState({ kind: "Loading" });
    runResult(
      client.page(catalog.server, library.section.key, {
        start: 0,
        size: pageSize,
        sort,
      }),
    ).then((result) => {
      if (cancelled) return;
      setState(
        Result.isSuccess(result)
          ? {
              kind: "Loaded",
              items: result.success.items,
              totalSize: result.success.totalSize,
              loadingMore: false,
              moreError: null,
            }
          : { kind: "Failed", message: describe(result.failure) },
      );
    });
    return () => {
      cancelled = true;
    };
  }, [client, catalog.server, library, sort, attempt]);

  if (openList !== null) {
    return (
      <ListView
        client={client}
        catalog={catalog}
        list={openList}
        shape={shape}
        onBack={() => setOpenList(null)}
        onDeleted={(playlist) => {
          removePlaylist(playlist);
          setOpenList(null);
        }}
        onSelect={props.onSelect}
      />
    );
  }

  async function loadMore() {
    if (state.kind !== "Loaded" || state.loadingMore) return;
    setState({ ...state, loadingMore: true, moreError: null });
    const result = await runResult(
      client.page(catalog.server, library.section.key, {
        start: state.items.length,
        size: pageSize,
        sort,
      }),
    );
    setState((now) => {
      if (now.kind !== "Loaded") return now;
      if (Result.isFailure(result))
        return { ...now, loadingMore: false, moreError: describe(result.failure) };
      const seen = new Set(now.items.map((i) => i.ratingKey));
      const added = result.success.items.filter((i) => !seen.has(i.ratingKey));
      return {
        kind: "Loaded",
        items: [...now.items, ...added],
        totalSize: result.success.totalSize,
        loadingMore: false,
        moreError: null,
      };
    });
  }

  const nonEmptyHubs = extras.hubs.filter((h) => h.items.length > 0);

  if (pivot === "recommended") {
    if (extrasLoading && nonEmptyHubs.length === 0) {
      return (
        <GridSkelly
          name="multiplex-recommended"
          shape={shape}
          label={`Loading ${sectionTitle(library)} recommendations`}
        />
      );
    }
    if (nonEmptyHubs.length > 0) {
      return (
        <div className="-mx-4 flex flex-col gap-8 md:-mx-8">
          {nonEmptyHubs.map((hub) => (
            <MediaCarousel
              key={hub.id}
              header={<h2 className="text-2xl font-semibold tracking-tight">{hub.title}</h2>}
            >
              {hub.items.map((item) => (
                <ItemTile
                  key={item.ratingKey}
                  server={catalog.server}
                  item={item}
                  channels={catalog.channels}
                  onSelect={props.onSelect}
                  onPlay={props.onPlay}
                  onWatchTogether={props.onWatchTogether}
                />
              ))}
            </MediaCarousel>
          ))}
        </div>
      );
    }
  }

  if (pivot === "collections") {
    if (extrasLoading && extras.collections.length === 0) {
      return (
        <GridSkelly
          name="multiplex-collections"
          shape={shape}
          label={`Loading ${sectionTitle(library)} collections`}
        />
      );
    }
    if (extras.collections.length === 0) {
      return (
        <p className="text-muted-foreground text-sm">
          No collections in {sectionTitle(library)} yet.
        </p>
      );
    }
    return (
      <ul
        className="grid grid-cols-[repeat(auto-fill,minmax(min(160px,100%),1fr))] justify-items-center gap-x-3 md:justify-items-start gap-y-5 sm:gap-x-4"
        data-shape={shape}
        aria-label={`${sectionTitle(library)} collections`}
      >
        {extras.collections.map((collection) => (
          <li key={collection.ratingKey}>
            <MediaPosterCard
              title={collection.title}
              subtitle={
                collection.childCount === undefined
                  ? undefined
                  : Format.itemCount(collection.childCount)
              }
              thumb={collection.thumb}
              shape={library.kind === "music" ? "square" : "poster"}
              onOpen={() => setOpenList({ kind: "Collection", collection })}
            />
          </li>
        ))}
      </ul>
    );
  }

  if (pivot === "playlists") {
    if (extrasLoading && extras.playlists.length === 0) {
      return (
        <GridSkelly
          name="multiplex-playlists"
          shape={shape}
          label={`Loading ${sectionTitle(library)} playlists`}
        />
      );
    }
    if (extras.playlists.length === 0) {
      return (
        <p className="text-muted-foreground text-sm">
          No playlists for {sectionTitle(library)} yet.
        </p>
      );
    }
    return (
      <ul
        className="grid grid-cols-[repeat(auto-fill,minmax(min(160px,100%),1fr))] justify-items-center gap-x-3 md:justify-items-start gap-y-5 sm:gap-x-4"
        data-shape={shape}
        aria-label={`${sectionTitle(library)} playlists`}
      >
        {extras.playlists.map((playlist) => (
          <li key={playlist.ratingKey}>
            <MediaPosterCard
              title={playlist.title}
              subtitle={
                playlist.leafCount === undefined ? undefined : Format.itemCount(playlist.leafCount)
              }
              thumb={playlist.composite}
              shape={playlist.playlistType === "audio" ? "square" : "poster"}
              onOpen={() => setOpenList({ kind: "Playlist", playlist })}
            />
          </li>
        ))}
      </ul>
    );
  }

  return (
    <div className="flex flex-col gap-6">
      {!showControls ? (
        <SectionShelves
          catalog={catalog}
          library={library}
          extras={extras}
          onSelect={props.onSelect}
          onOpen={setOpenList}
        />
      ) : null}

      {state.kind === "Loading" ? (
        <GridSkelly
          name="multiplex-library-grid"
          shape={shape}
          label={`Loading ${sectionTitle(library)}`}
        />
      ) : state.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          Could not load {sectionTitle(library)}: {state.message}{" "}
          <Button type="button" variant="ghost" size="sm" onClick={() => setAttempt((a) => a + 1)}>
            Retry
          </Button>
        </p>
      ) : (
        (() => {
          const shown = shownIn(library, state.items);
          const count = LibraryTabs.count(state.items.length, shown.length, state.totalSize);
          const hasMore = state.items.length < state.totalSize;
          return (
            <section className="flex flex-col gap-4">
              {showControls ? (
                <div className="flex flex-wrap items-center gap-2 text-sm">
                  <SortSelect sort={sort} onChange={props.onSortChange} />
                  {count > 0 ? (
                    <span className="text-muted-foreground ml-1 tabular-nums">{count}</span>
                  ) : null}
                </div>
              ) : (
                <div className="flex items-center justify-between gap-2">
                  <h2 className="text-xl font-semibold tracking-tight">{sectionTitle(library)}</h2>
                  <Badge variant="secondary">{Format.itemCount(count)}</Badge>
                </div>
              )}
              <ul
                className="grid grid-cols-[repeat(auto-fill,minmax(min(160px,100%),1fr))] justify-items-center gap-x-3 md:justify-items-start gap-y-5 sm:gap-x-4"
                data-shape={shape}
                aria-label={`${sectionTitle(library)} items`}
              >
                {shown.map((item) => (
                  <li key={item.ratingKey}>
                    <ItemTile
                      server={catalog.server}
                      item={item}
                      channels={catalog.channels}
                      onSelect={props.onSelect}
                      onPlay={props.onPlay}
                      onWatchTogether={props.onWatchTogether}
                    />
                  </li>
                ))}
              </ul>
              {state.moreError ? (
                <p className="text-destructive text-sm" role="alert">
                  {state.moreError}
                </p>
              ) : null}
              {hasMore ? (
                <div className="flex justify-center pt-2">
                  <Button
                    type="button"
                    variant="outline"
                    loading={state.loadingMore}
                    onClick={() => void loadMore()}
                  >
                    Load more
                  </Button>
                </div>
              ) : null}
            </section>
          );
        })()
      )}
    </div>
  );
}

export function SectionShelves(props: {
  readonly catalog: Catalog;
  readonly library?: Library | undefined;
  readonly extras: SectionExtras;
  readonly onSelect: (item: MediaItem) => void;
  readonly onOpen: (list: OpenList) => void;
}) {
  const { catalog, library, extras } = props;
  const hubs = extras.hubs.filter((h) => h.items.length > 0);
  if (hubs.length === 0 && extras.collections.length === 0 && extras.playlists.length === 0)
    return null;

  return (
    <div className="-mx-4 flex flex-col gap-6 md:-mx-8">
      {hubs.map((hub) => (
        <MediaCarousel
          key={hub.id}
          header={<h2 className="text-xl font-semibold tracking-tight">{hub.title}</h2>}
        >
          {hub.items.map((item) => (
            <ItemTile
              key={item.ratingKey}
              server={catalog.server}
              item={item}
              channels={catalog.channels}
              onSelect={props.onSelect}
            />
          ))}
        </MediaCarousel>
      ))}
      {extras.collections.length > 0 ? (
        <MediaCarousel
          header={<h2 className="text-xl font-semibold tracking-tight">Collections</h2>}
        >
          {extras.collections.map((collection) => (
            <MediaPosterCard
              key={collection.ratingKey}
              title={collection.title}
              subtitle={
                collection.childCount === undefined
                  ? undefined
                  : Format.itemCount(collection.childCount)
              }
              thumb={collection.thumb}
              shape={library?.kind === "music" ? "square" : "poster"}
              onOpen={() => props.onOpen({ kind: "Collection", collection })}
            />
          ))}
        </MediaCarousel>
      ) : null}
      {extras.playlists.length > 0 ? (
        <MediaCarousel header={<h2 className="text-xl font-semibold tracking-tight">Playlists</h2>}>
          {extras.playlists.map((playlist) => (
            <MediaPosterCard
              key={playlist.ratingKey}
              title={playlist.title}
              subtitle={
                playlist.leafCount === undefined ? undefined : Format.itemCount(playlist.leafCount)
              }
              thumb={playlist.composite}
              shape={playlist.playlistType === "audio" ? "square" : "poster"}
              onOpen={() => props.onOpen({ kind: "Playlist", playlist })}
            />
          ))}
        </MediaCarousel>
      ) : null}
    </div>
  );
}

const listTitle = (list: OpenList) =>
  list.kind === "Collection" ? list.collection.title : list.playlist.title;

type ListItems =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
  | { readonly kind: "Loaded"; readonly items: readonly MediaItem[] };

type Deleting =
  | { readonly kind: "Idle" }
  | { readonly kind: "Confirming" }
  | { readonly kind: "Deleting" }
  | { readonly kind: "Failed"; readonly message: string };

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
    <section className="flex flex-col gap-5" aria-label={title}>
      <div className="flex flex-wrap items-center justify-between gap-3">
        <div className="flex items-center gap-3">
          <Button type="button" variant="ghost" size="sm" onClick={props.onBack}>
            <ArrowLeft className="size-4" />‹ All items
          </Button>
          <h2 className="text-xl font-semibold tracking-tight">{title}</h2>
          {items.kind === "Loaded" ? (
            <Badge variant="secondary">{Format.itemCount(items.items.length)}</Badge>
          ) : null}
        </div>
        {list.kind === "Playlist" ? (
          <div className="flex items-center gap-2">
            <Button
              type="button"
              variant={deleting.kind === "Confirming" ? "destructive" : "outline"}
              size="sm"
              loading={deleting.kind === "Deleting"}
              onClick={() => props.onDelete(list.playlist)}
            >
              <Trash2 className="size-3.5" />
              {deleting.kind === "Confirming" ? `Delete "${title}"` : "Delete playlist"}
            </Button>
            {deleting.kind === "Confirming" ? (
              <Button type="button" variant="ghost" size="sm" onClick={props.onCancelDelete}>
                Keep
              </Button>
            ) : null}
          </div>
        ) : null}
      </div>

      {deleting.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          {deleting.message}
        </p>
      ) : null}

      {items.kind === "Loading" ? (
        <GridSkelly name="multiplex-curated-grid" shape={props.shape} label={`Loading ${title}`} />
      ) : items.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          Could not load {title}: {items.message}{" "}
          <Button type="button" variant="ghost" size="sm" onClick={props.onRetry}>
            Retry
          </Button>
        </p>
      ) : items.items.length === 0 ? (
        <p className="text-muted-foreground text-sm">{title} is empty.</p>
      ) : (
        <ul
          className="grid grid-cols-[repeat(auto-fill,minmax(min(160px,100%),1fr))] justify-items-center gap-x-3 md:justify-items-start gap-y-5 sm:gap-x-4"
          data-shape={props.shape}
          aria-label={`${title} items`}
        >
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
      )}
    </section>
  );
}
