import { Effect, Result } from "effect";
import { ArrowLeft, Check, Pencil, Trash2, X } from "lucide-react";
import { type ReactNode, useEffect, useMemo, useRef, useState } from "react";
import { BrowseQuery, type BrowseType, type BrowseValue, LibraryPivot } from "../client/browse";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import {
  type Channel,
  type Collection,
  type Library,
  MediaKind,
  type MediaItem,
  type SectionHub,
} from "../client/library";
import { SidebarPins } from "../client/pinnedSources";
import { type Playlist, Playlists, type PlaylistType } from "../client/playlists";
import { Button } from "../components/ui/button";
import { LibraryControls } from "../components/v1/LibraryControls";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard } from "../components/v1/MediaPosterCard";
import { Ambience } from "./Ambience";
import { categoryGridClass, gridClass } from "./gridClass";
import { type Catalog, HubLink, type HubPage, ItemTile, RowTitle, shelfTypes } from "./Home";
import { worded, words } from "./Hero";
import { InAppLink } from "./inAppLink";
import { useKept, useStored } from "./kept";
import { GridSkelly } from "./Loading";
import { type GridShape, PagedGrid } from "./PagedGrid";
import { GuideSkelly, PlaylistSkelly, RowsSkelly, SongsSkelly } from "./pageSkeletons";
import { HiddenHeading } from "./PageTitle";
import { type PlaylistEdits, PlaylistList, PlaylistName, usePlaylistEdits } from "./PlaylistList";
import { type ListAbout, ListHeader } from "./ListHeader";
import { Route } from "./router";
import { runResult } from "./run";
import { everyPlaylist, type LoadPage, titlesIn } from "./pageCache";
import { useServerHref, useServerImage } from "./serverImages";
import { usePageCache, useWarm } from "./warm";
import { isMusic } from "./songs";
import { Problem } from "../client/problem";
import { LoadFailed, ProblemText } from "../components/ui/problem";
import { cn } from "../lib/utils";
import { TrackList } from "./TrackList";
import { TvGuide } from "./TvGuide";

const tabOrder: readonly MediaKind[] = ["movies", "tv", "music", "liveTv", "photos"];

const gridShape: Record<MediaKind, GridShape> = {
  movies: "poster",
  tv: "poster",
  music: "square",
  liveTv: "poster",
  photos: "photo",
};

/** The shape of what a playlist holds. */
export const playlistShape: Record<PlaylistType, GridShape> = {
  video: "poster",
  audio: "square",
  photo: "photo",
};

/** A library shows when it holds something, or when nobody knows yet whether it does. */
const isShown = (catalog: Catalog, library: Library) =>
  catalog.partial === true ||
  library.items.some((item) => shelfTypes[library.kind].includes(item.type));

export type LibraryRoute = Extract<Route, { readonly kind: "Library" | "Section" }>;
export type HubRoute = Extract<Route, { readonly kind: "Hub" }>;
export type SectionRoute = Extract<Route, { readonly kind: "Section" }>;

export type LibraryTab =
  | { readonly kind: "Section"; readonly library: Library; readonly pinned: boolean }
  | { readonly kind: "LiveTv" };

const sectionTitle = (library: Library) => library.section.title || MediaKind.label(library.kind);

export const LibraryTabs = {
  available: (catalog: Catalog): readonly MediaKind[] =>
    tabOrder.filter(
      (kind) =>
        catalog.libraries.some((l) => l.kind === kind && isShown(catalog, l)) ||
        (kind === "liveTv" && catalog.channels.length > 0),
    ),

  pinned: (catalog: Catalog): readonly Library[] =>
    catalog.pinned.flatMap((pin) => {
      const library = catalog.libraries.find(
        (l) =>
          isShown(catalog, l) &&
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
            .filter((l) => l.kind === kind && isShown(catalog, l) && !pinned.includes(l))
            .map((library) => ({ kind: "Section", library, pinned: false })),
    );
    return [
      ...pinned.map((library): LibraryTab => ({ kind: "Section", library, pinned: true })),
      ...rest,
    ];
  },

  select: (
    tabs: readonly LibraryTab[],
    route: LibraryRoute,
    /** Whether the server has Live TV is not known yet, so the way to it is not a wrong one. */
    isPartial = false,
  ): LibraryTab | undefined => {
    const wanted =
      route.kind === "Section"
        ? tabs.find((t) => t.kind === "Section" && t.library.section.key === route.sectionKey)
        : route.media === null
          ? undefined
          : tabs.find((t) =>
              t.kind === "LiveTv" ? route.media === "liveTv" : t.library.kind === route.media,
            );
    if (wanted === undefined && isPartial && route.kind === "Library" && route.media === "liveTv")
      return { kind: "LiveTv" };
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

  /** The shape of what a row lists, which its library tells. */
  rowShape: (catalog: Catalog, rowKey: string): GridShape => {
    const sectionKey = /^\/(?:library|hubs)\/sections\/([^/?]+)/.exec(rowKey)?.[1];
    const library = catalog.libraries.find((l) => l.section.key === sectionKey);
    return library === undefined ? "poster" : gridShape[library.kind];
  },

  /** The tabs a library has: the ones its server offers, and the one an address asks for. */
  pivots: (catalog: Catalog, sectionKey: string, route: LibraryRoute): readonly LibraryPivot[] => {
    const offered = catalog.pivots?.[sectionKey] ?? LibraryPivot.literals;
    const asked = route.kind === "Section" ? route.pivot : undefined;
    return LibraryPivot.literals.filter((pivot) => pivot === asked || offered.includes(pivot));
  },

  /** Which of a library's `pivots` an address shows. */
  pivot: (route: LibraryRoute, pivots: readonly LibraryPivot[]): LibraryPivot =>
    (route.kind === "Section" ? route.pivot : undefined) ?? pivots[0] ?? "recommended",

  label: (tab: LibraryTab) =>
    tab.kind === "LiveTv" ? MediaKind.label("liveTv") : sectionTitle(tab.library),
} as const;

export type ItemActions = {
  /** Opens an item; a photo turns to the others in `list`. */
  readonly onSelect: (item: MediaItem, list?: readonly MediaItem[]) => void;
  /** Plays an item, and after a song the ones that follow it in `list`. */
  readonly onPlay?: ((item: MediaItem, list?: readonly MediaItem[]) => void) | undefined;
  readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
};

/** One library, on the tab its address names; or the Live TV guide. */
export function LibraryView(
  props: ItemActions & {
    readonly client: WebClient;
    readonly catalog: Catalog;
    readonly route: LibraryRoute;
    /** Another tab of this library, or the same one filtered or sorted differently. */
    readonly onRoute: (route: SectionRoute, mode: "push" | "replace") => void;
    /** Opens everything in one of the library's rows. */
    readonly onOpenHub: (hub: HubPage) => void;
    /** Opens the page of a collection in the library `sectionKey`. */
    readonly onOpenCollection: (collection: Collection, sectionKey: string) => void;
    readonly onTune: (channel: Channel) => void;
    /** Opens the page of a playlist, from the library `sectionKey`. */
    readonly onOpenPlaylist: (playlist: Playlist, sectionKey: string) => void;
    /** Under the library's own header on a phone. */
    readonly isPhone?: boolean;
  },
) {
  const { client, catalog, route, isPhone = false } = props;
  const current = useMemo(
    () => LibraryTabs.select(LibraryTabs.of(catalog), route, catalog.partial),
    [catalog, route],
  );
  return (
    <Ambience
      // Another library starts with its own light.
      key={current?.kind === "Section" ? current.library.section.key : current?.kind}
      className="flex min-w-0 flex-1 flex-col gap-6 px-4 py-4 pb-24 md:px-8 md:pb-10"
    >
      <HiddenHeading>
        {current === undefined ? "Library" : LibraryTabs.label(current)}
      </HiddenHeading>
      {current === undefined ? (
        <p className="text-muted-foreground text-sm">
          {catalog.server.name} has no movie, TV, music, Live TV or photo libraries yet. Add one in
          Plex and it shows up here.
        </p>
      ) : current.kind === "LiveTv" && catalog.channels.length === 0 ? (
        <GuideSkelly label="Loading the TV guide" />
      ) : current.kind === "LiveTv" ? (
        <TvGuide
          client={client}
          server={catalog.server}
          channels={catalog.channels}
          onTune={props.onTune}
        />
      ) : (
        <Section
          key={`${catalog.server.machineIdentifier}-${current.library.section.key}`}
          client={client}
          server={catalog.server}
          library={current.library}
          isPhone={isPhone}
          pivot={LibraryTabs.pivot(
            route,
            LibraryTabs.pivots(catalog, current.library.section.key, route),
          )}
          query={route.kind === "Section" ? route.query : undefined}
          onRoute={props.onRoute}
          onOpenHub={props.onOpenHub}
          onOpenCollection={(collection) =>
            props.onOpenCollection(collection, current.library.section.key)
          }
          onOpenPlaylist={(playlist) => props.onOpenPlaylist(playlist, current.library.section.key)}
          onSelect={props.onSelect}
          onPlay={props.onPlay}
          onWatchTogether={props.onWatchTogether}
        />
      )}
    </Ambience>
  );
}

type SectionProps = ItemActions & {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly library: Library;
  readonly isPhone: boolean;
};

function Section(
  props: SectionProps & {
    readonly pivot: LibraryPivot;
    readonly query: BrowseQuery | undefined;
    readonly onRoute: (route: SectionRoute, mode: "push" | "replace") => void;
    readonly onOpenHub: (hub: HubPage) => void;
    readonly onOpenCollection: (collection: Collection) => void;
    readonly onOpenPlaylist: (playlist: Playlist) => void;
  },
) {
  const { client, server, library, onRoute } = props;
  const sectionKey = library.section.key;
  const shared = {
    client,
    server,
    library,
    isPhone: props.isPhone,
    onSelect: props.onSelect,
    onPlay: props.onPlay,
    onWatchTogether: props.onWatchTogether,
  };
  switch (props.pivot) {
    case "recommended":
      return <Recommended {...shared} onOpenHub={props.onOpenHub} />;
    case "library":
      return (
        <BrowseTab
          {...shared}
          query={props.query ?? BrowseQuery.empty}
          onChange={(query) => onRoute(browsed(sectionKey, query), "push")}
        />
      );
    case "collections":
      return <Collections {...shared} onOpen={props.onOpenCollection} />;
    case "playlists":
      return <LibraryPlaylists {...shared} onOpen={props.onOpenPlaylist} />;
    case "categories":
      return (
        <Categories
          {...shared}
          routeOf={(category) => categoryRoute(sectionKey, category)}
          onOpen={(route) => onRoute(route, "push")}
        />
      );
  }
}

/** Pictures start as far below the header as the words that head a row do. */
const topOfGrid = "pt-2";

const Quiet = ({ children }: { readonly children: string }) => (
  <p className="text-muted-foreground text-sm">{children}</p>
);

function Recommended(props: SectionProps & { readonly onOpenHub: (hub: HubPage) => void }) {
  const { client, server, library } = props;
  const title = sectionTitle(library);
  const { state, retry } = useKept(
    usePageCache().hubs,
    library.section.key,
    () => client.sectionHubs(server, library.section.key),
    "All",
  );
  if (state.kind === "Loading")
    return (
      <RowsSkelly shape={gridShape[library.kind]} label={`Loading ${title} recommendations`} />
    );
  if (state.kind === "Failed")
    return <LoadFailed what={`${title} recommendations`} problem={state.problem} onRetry={retry} />;
  return <HubRows {...props} title={title} hubs={state.value} />;
}

export function HubRows(
  props: ItemActions & {
    readonly title: string;
    readonly hubs: readonly SectionHub[];
    readonly onOpenHub: (hub: HubPage) => void;
  },
) {
  const hubs = props.hubs.filter((hub) => hub.items.length > 0);
  if (hubs.length === 0)
    return <Quiet>{`Plex has no recommendations for ${props.title} yet.`}</Quiet>;
  return (
    <div className="-mx-4 flex flex-col gap-4 sm:gap-8 md:-mx-8 md:gap-10">
      {hubs.map((hub) => (
        <MediaCarousel
          key={hub.id}
          header={
            hub.key === undefined ? (
              <RowTitle>{hub.title}</RowTitle>
            ) : (
              <HubLink hub={{ key: hub.key, title: hub.title }} onOpen={props.onOpenHub} />
            )
          }
        >
          {hub.items.map((item) => (
            <ItemTile
              key={item.ratingKey}
              item={item}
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

const noTypes: readonly BrowseType[] = [];

/** What a library with several types of titles lists first, to hold its place until it says so. */
const firstType: Partial<Record<MediaKind, string>> = { tv: "TV Shows", music: "Artists" };

const listKeyOf = (sectionKey: string, query: BrowseQuery) =>
  `section:${sectionKey}?${new URLSearchParams(BrowseQuery.params(query))}`;

/** A row or three, which is what shows first. */
const firstPictures = 12;
/** How long the list on screen waits for the pictures of the next one. */
const picturesMs = 600;

/**
 * Which list is on screen: the one that the viewer asks for, or the last one until that is there,
 * with its first pictures. Also what they changed, for as long as it is on its way.
 */
function useShownQuery(sectionKey: string, query: BrowseQuery, load: LoadPage) {
  const { lists, readList } = usePageCache();
  const warm = useWarm();
  const listKey = listKeyOf(sectionKey, query);
  const last = useRef(query);
  /** The list that was waited for. One that did not come says why itself. */
  const [arrived, setArrived] = useState<string>();
  const asked = useRef({ listKey, isKnown: true });
  if (asked.current.listKey !== listKey)
    asked.current = { listKey, isKnown: lists.peek(listKey) !== undefined };
  const before = listKeyOf(sectionKey, last.current);
  const isWaiting =
    !asked.current.isKnown &&
    arrived !== listKey &&
    before !== listKey &&
    lists.peek(before) !== undefined;
  if (!isWaiting) last.current = query;
  const latest = useRef({ load, warm });
  latest.current = { load, warm };
  useEffect(() => {
    if (!isWaiting) return;
    let isOver = false;
    async function wait() {
      const page = await readList(listKey, 0, (options) => latest.current.load(options));
      if (isOver) return;
      if (Result.isSuccess(page))
        await Promise.race([
          latest.current.warm?.first(titlesIn(page.success.rows).slice(0, firstPictures)),
          new Promise((done) => setTimeout(done, picturesMs)),
        ]);
      if (!isOver) setArrived(listKey);
    }
    void wait();
    return () => {
      isOver = true;
    };
  }, [isWaiting, listKey, readList]);
  const shown = last.current;
  return { shown, waitsFor: isWaiting ? BrowseQuery.changed(shown, query) : undefined };
}

function BrowseTab(
  props: SectionProps & {
    readonly query: BrowseQuery;
    readonly onChange: (query: BrowseQuery) => void;
  },
) {
  const { client, server, library, query } = props;
  const sectionKey = library.section.key;
  const title = sectionTitle(library);
  const cache = usePageCache();
  // Without them the library still lists by title; there is just nothing to filter by.
  const { state: types } = useKept(cache.types, sectionKey, () =>
    client.browseTypes(server, sectionKey),
  );
  const load =
    (wanted: BrowseQuery): LoadPage =>
    (options) =>
      client.page(server, sectionKey, { ...options, query: wanted });
  const { shown, waitsFor } = useShownQuery(sectionKey, query, load(query));
  const listKey = listKeyOf(sectionKey, shown);
  const total = useStored(cache.lists, listKey)?.totalSize;
  return (
    <section
      className="flex flex-col gap-4"
      aria-label={title}
      aria-busy={waitsFor === undefined ? undefined : true}
    >
      <LibraryControls
        client={client}
        server={server}
        types={
          types.kind === "Loading" ? undefined : types.kind === "Loaded" ? types.value : noTypes
        }
        firstType={firstType[library.kind]}
        isPhone={props.isPhone}
        query={query}
        waitsFor={waitsFor}
        total={total}
        onChange={props.onChange}
      />
      <PagedGrid
        listKey={listKey}
        load={load(shown)}
        label={title}
        shape={gridShape[library.kind]}
        emptyMessage={
          Object.keys(shown.filters).length > 0
            ? `Nothing in ${title} matches this filter.`
            : `${title} has nothing here yet.`
        }
        onSelect={props.onSelect}
        onPlay={props.onPlay}
        onWatchTogether={props.onWatchTogether}
      />
    </section>
  );
}

function Collections(props: SectionProps & { readonly onOpen: (collection: Collection) => void }) {
  const hrefOf = useServerHref();
  const { client, server, library } = props;
  const title = sectionTitle(library);
  const { state, retry } = useKept(
    usePageCache().collections,
    library.section.key,
    () => client.collections(server, library.section.key),
    "All",
  );
  if (state.kind === "Loading")
    return (
      <div className={topOfGrid}>
        <GridSkelly
          name="multiplex-collections"
          shape={gridShape[library.kind]}
          label={`Loading ${title} collections`}
        />
      </div>
    );
  if (state.kind === "Failed")
    return <LoadFailed what={`${title} collections`} problem={state.problem} onRetry={retry} />;
  if (state.value.length === 0) return <Quiet>{`No collections in ${title} yet.`}</Quiet>;
  return (
    <ul className={cn(gridClass, topOfGrid)} aria-label={`${title} collections`}>
      {state.value.map((collection) => (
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
            href={hrefOf({
              kind: "Collection",
              ratingKey: collection.ratingKey,
              title: collection.title,
            })}
            onOpen={() => props.onOpen(collection)}
          />
        </li>
      ))}
    </ul>
  );
}

function LibraryPlaylists(props: SectionProps & { readonly onOpen: (playlist: Playlist) => void }) {
  const { client, server, library } = props;
  const title = sectionTitle(library);
  const hrefOf = useServerHref();
  const { state, retry } = useKept(
    usePageCache().playlists,
    everyPlaylist,
    () => client.playlists(server),
    "All",
  );
  if (state.kind === "Loading")
    return (
      <div className={topOfGrid}>
        <GridSkelly
          name="multiplex-playlists"
          shape={gridShape[library.kind]}
          label={`Loading ${title} playlists`}
        />
      </div>
    );
  if (state.kind === "Failed")
    return <LoadFailed what={`${title} playlists`} problem={state.problem} onRetry={retry} />;
  const playlists = Playlists.ofKind(state.value, library.kind);
  if (playlists.length === 0) return <Quiet>{`No playlists for ${title} yet.`}</Quiet>;
  return (
    <ul className={cn(gridClass, topOfGrid)} aria-label={`${title} playlists`}>
      {playlists.map((playlist) => (
        <li key={playlist.ratingKey}>
          <MediaPosterCard
            title={playlist.title}
            subtitle={
              playlist.leafCount === undefined ? undefined : Format.itemCount(playlist.leafCount)
            }
            thumb={playlist.composite}
            shape={playlist.playlistType === "audio" ? "square" : "poster"}
            href={hrefOf({
              kind: "Playlist",
              ratingKey: playlist.ratingKey,
              title: playlist.title,
            })}
            onOpen={() => props.onOpen(playlist)}
          />
        </li>
      ))}
    </ul>
  );
}

function Categories(
  props: SectionProps & {
    readonly routeOf: (category: BrowseValue) => SectionRoute;
    readonly onOpen: (route: SectionRoute) => void;
  },
) {
  const { client, server, library } = props;
  const title = sectionTitle(library);
  const { state, retry } = useKept(
    usePageCache().categories,
    library.section.key,
    () => client.categories(server, library.section.key),
    "All",
  );
  if (state.kind === "Loading")
    return (
      <div className={topOfGrid}>
        <GridSkelly
          name="multiplex-categories"
          shape="category"
          label={`Loading ${title} categories`}
        />
      </div>
    );
  if (state.kind === "Failed")
    return <LoadFailed what={`${title} categories`} problem={state.problem} onRetry={retry} />;
  if (state.value.length === 0) return <Quiet>No categories in this library.</Quiet>;
  return (
    <ul className={cn(categoryGridClass, topOfGrid)} aria-label={`${title} categories`}>
      {state.value.map((category) => {
        const route = props.routeOf(category);
        return (
          <li key={category.key}>
            <CategoryTile category={category} route={route} onOpen={() => props.onOpen(route)} />
          </li>
        );
      })}
    </ul>
  );
}

/** The Library tab of `sectionKey`, as `query` narrows and orders it. */
const browsed = (sectionKey: string, query: BrowseQuery): SectionRoute => ({
  kind: "Section",
  sectionKey,
  pivot: "library",
  ...(BrowseQuery.same(query, BrowseQuery.empty) ? {} : { query }),
});

/** The library of `sectionKey` with only what is in `category`. */
const categoryRoute = (sectionKey: string, category: BrowseValue) =>
  browsed(sectionKey, BrowseQuery.ofCategory(category.key));

/** Everything in `category` of a library as a page of its own, for a place that is no library. */
export const categoryPage = (sectionKey: string, category: BrowseValue): HubRoute => ({
  kind: "Hub",
  key: `/library/sections/${encodeURIComponent(sectionKey)}/all?${new URLSearchParams(
    BrowseQuery.params(BrowseQuery.ofCategory(category.key)),
  )}`,
  title: category.title,
});

export function CategoryTile(props: {
  /** `Small` has its name in the corner, for many of them on a phone. */
  readonly size?: "Small";
  readonly category: BrowseValue;
  readonly route: Route;
  readonly onOpen: () => void;
}) {
  const { category } = props;
  const art = useServerImage(category.thumb, 640, 360);
  const hrefOf = useServerHref();
  const isSmall = props.size === "Small";
  return (
    <a
      href={hrefOf(props.route)}
      onClick={(event) => InAppLink.follow(event, props.onOpen)}
      className={cn(
        "group bg-muted focus-visible:ring-ring relative flex overflow-hidden rounded-lg shadow-md transition-transform outline-none focus-visible:ring-2 active:scale-[0.99]",
        isSmall ? "aspect-2/1 items-end" : "aspect-video items-center justify-center",
      )}
    >
      {art === undefined ? null : (
        <img src={art} alt="" className="absolute inset-0 size-full object-cover" />
      )}
      <span
        className={cn(
          "absolute inset-0",
          isSmall
            ? "bg-linear-to-t from-black/65 via-black/15 to-transparent"
            : "bg-black/45 transition-colors group-hover:bg-black/30",
        )}
      />
      <span
        className={cn(
          "relative font-semibold text-white drop-shadow",
          isSmall ? "line-clamp-2 p-3 text-base leading-tight" : "px-3 text-center text-lg",
        )}
      >
        {category.title}
      </span>
    </a>
  );
}

export type OpenList =
  | {
      readonly kind: "Collection";
      /** Opened by its address, it has a name only. */
      readonly collection: Omit<Collection, "key">;
    }
  | { readonly kind: "Playlist"; readonly playlist: Playlist };

function listAbout(list: OpenList, server: VerifiedServer, items: readonly MediaItem[]): ListAbout {
  if (list.kind === "Playlist") {
    const { title, composite, thumb } = list.playlist;
    return {
      kind: "Playlist",
      title,
      cover: composite ?? thumb,
      // Plex draws it from four in the list, which makes a square.
      shape: "square",
      backdrop: undefined,
      summary: undefined,
      route: undefined,
    };
  }
  const { ratingKey, title, thumb, art, summary } = list.collection;
  return {
    kind: "Collection",
    title,
    cover: thumb ?? art,
    shape: items.length > 0 && items.every(isMusic) ? "square" : "poster",
    backdrop: art ?? thumb,
    summary,
    route: Route.on({ kind: "Collection", ratingKey, title }, server.machineIdentifier),
  };
}

/**
 * A collection opened by its address says only what it is called. The library its titles are in
 * lists it with its cover.
 */
function useCollectionAbout(
  client: WebClient,
  server: VerifiedServer,
  list: OpenList,
  items: readonly MediaItem[] | undefined,
): OpenList {
  const { collection } = usePageCache();
  const { ratingKey } = list.kind === "Collection" ? list.collection : list.playlist;
  const isPictured =
    list.kind === "Collection" &&
    (list.collection.thumb !== undefined || list.collection.art !== undefined);
  // For its address, which names it only.
  const about = isPictured ? list.collection : undefined;
  useEffect(() => {
    if (about !== undefined) collection.offer(ratingKey, { collection: { key: "", ...about } });
  }, [collection, ratingKey, about]);
  const isWanted = list.kind === "Collection" && !isPictured && items !== undefined;
  const { state } = useKept(collection, isWanted ? ratingKey : undefined, () =>
    client
      .collectionOf(server, ratingKey, items ?? [])
      .pipe(Effect.map((found) => (found === undefined ? {} : { collection: found }))),
  );
  // Without it the page still has its titles.
  const found = isWanted && state.kind === "Loaded" ? state.value.collection : undefined;
  return found === undefined ? list : { kind: "Collection", collection: found };
}

type ListItems =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly problem: Problem }
  | { readonly kind: "Loaded"; readonly items: readonly MediaItem[] };

type Deleting =
  | { readonly kind: "Idle" }
  | { readonly kind: "Confirming" }
  | { readonly kind: "Deleting" }
  | { readonly kind: "Failed"; readonly problem: Problem };

/** Films and episodes are rows that say what each is; songs have a list of their own. */
const isFilmed = (playlist: Playlist) => playlist.playlistType === "video";

/** Everything in one collection or playlist. */
export function ListView(
  props: ItemActions & {
    readonly client: WebClient;
    readonly server: VerifiedServer;
    readonly list: OpenList;
    readonly shape: GridShape;
    /** `h1` when the list is a page of its own. */
    readonly heading?: "h1" | "h2";
    readonly onBack: () => void;
    readonly onDeleted?: (playlist: Playlist) => void;
    readonly onRenamed?: (title: string) => void;
    /** Its titles were moved or removed: with why, when that did not work. */
    readonly onEdited?: (problem: Problem | undefined) => void;
    /** What is in it, once that is known. */
    readonly onLoaded?: (items: readonly MediaItem[]) => void;
  },
) {
  const { client, server, list } = props;
  const [deleting, setDeleting] = useState<Deleting>({ kind: "Idle" });
  const ratingKey =
    list.kind === "Collection" ? list.collection.ratingKey : list.playlist.ratingKey;

  const [isEditing, setEditing] = useState(false);
  const cache = usePageCache();
  const { state, retry } = useKept(
    cache.children,
    ratingKey,
    (): Effect.Effect<readonly MediaItem[], { readonly message: string }> =>
      list.kind === "Collection"
        ? client.collectionItems(server, ratingKey)
        : client.playlistItems(server, ratingKey),
    "All",
  );

  const known = useCollectionAbout(
    client,
    server,
    list,
    state.kind === "Loaded" ? state.value : undefined,
  );

  // A smart playlist fills and orders itself.
  const changeable =
    list.kind === "Playlist" && list.playlist.smart !== true && state.kind === "Loaded"
      ? list.playlist
      : undefined;
  const edits = usePlaylistEdits({
    client,
    server,
    playlist: changeable,
    items: state.kind === "Loaded" ? state.value : [],
    onEdited: props.onEdited,
  });

  const onLoaded = useRef(props.onLoaded);
  onLoaded.current = props.onLoaded;
  useEffect(() => {
    if (state.kind === "Loaded") onLoaded.current?.(state.value);
  }, [state]);

  async function remove(playlist: Playlist) {
    setDeleting({ kind: "Deleting" });
    const result = await runResult(client.deletePlaylist(server, playlist));
    if (Result.isSuccess(result)) return props.onDeleted?.(playlist);
    setDeleting({
      kind: "Failed",
      problem: Problem.of(result.failure, { before: `${playlist.title} was not deleted.` }),
    });
  }

  return (
    <ListBody
      list={known}
      server={server}
      shape={props.shape}
      items={state.kind === "Loaded" ? { kind: "Loaded", items: state.value } : state}
      deleting={deleting}
      edits={edits}
      editor={
        changeable === undefined
          ? undefined
          : {
              isOpen: isEditing,
              onToggle: () => setEditing(!isEditing),
              name: (
                <PlaylistName
                  client={client}
                  server={server}
                  playlist={changeable}
                  onRenamed={(title) => {
                    if (isFilmed(changeable)) setEditing(false);
                    props.onRenamed?.(title);
                  }}
                />
              ),
            }
      }
      {...(props.heading === undefined ? {} : { heading: props.heading })}
      onBack={props.onBack}
      onRetry={retry}
      onDelete={(playlist) =>
        deleting.kind === "Confirming" ? void remove(playlist) : setDeleting({ kind: "Confirming" })
      }
      onCancelDelete={() => setDeleting({ kind: "Idle" })}
      onSelect={props.onSelect}
      onPlay={props.onPlay}
      onWatchTogether={props.onWatchTogether}
    />
  );
}

export function ListBody(
  props: ItemActions & {
    readonly list: OpenList;
    readonly server: VerifiedServer;
    readonly shape: GridShape;
    readonly items: ListItems;
    readonly deleting: Deleting;
    /** Moving and removing, for a list that can be changed. */
    readonly edits?: PlaylistEdits | undefined;
    /** Its name as a field. While it is open, songs and photos can be moved and removed too. */
    readonly editor?:
      | { readonly isOpen: boolean; readonly onToggle: () => void; readonly name: ReactNode }
      | undefined;
    readonly heading?: "h1" | "h2";
    readonly onBack: () => void;
    readonly onRetry: () => void;
    readonly onDelete: (playlist: Playlist) => void;
    readonly onCancelDelete: () => void;
  },
) {
  const { list, items, deleting, editor, onPlay, heading = "h2" } = props;
  const listsFilms = list.kind === "Playlist" && isFilmed(list.playlist);
  const [toOpen, toClose] = listsFilms ? ["Rename", "Cancel"] : ["Edit", "Done"];
  const listsSongs = list.kind === "Playlist" && list.playlist.playlistType === "audio";
  const loaded = items.kind === "Loaded" ? items.items : undefined;
  const about = listAbout(list, props.server, loaded ?? []);
  const { title } = about;
  const songs = listsSongs ? (loaded ?? []) : [];
  return (
    <section className="flex flex-col gap-5" aria-label={title}>
      <Button
        type="button"
        variant="ghost"
        size="sm"
        className="-ml-2.5 self-start"
        onClick={props.onBack}
      >
        <ArrowLeft className="size-4" />
        Back
      </Button>
      <ListHeader
        about={about}
        server={props.server}
        heading={heading}
        items={loaded}
        onPlay={onPlay}
      >
        {editor === undefined ? null : (
          <Button
            type="button"
            variant="outline"
            size="lg"
            className={worded}
            title={editor.isOpen ? toClose : toOpen}
            aria-expanded={editor.isOpen}
            onClick={editor.onToggle}
          >
            {!editor.isOpen ? <Pencil /> : listsFilms ? <X /> : <Check />}
            <span className={words}>{editor.isOpen ? toClose : toOpen}</span>
          </Button>
        )}
        {list.kind === "Playlist" ? (
          <>
            <Button
              type="button"
              variant={deleting.kind === "Confirming" ? "destructive" : "outline"}
              size="lg"
              className="min-h-11 lg:min-h-0"
              loading={deleting.kind === "Deleting"}
              onClick={() => props.onDelete(list.playlist)}
            >
              <Trash2 />
              {deleting.kind === "Confirming" ? `Delete "${title}"` : "Delete playlist"}
            </Button>
            {deleting.kind === "Confirming" ? (
              <Button
                type="button"
                variant="ghost"
                size="lg"
                className="min-h-11 lg:min-h-0"
                onClick={props.onCancelDelete}
              >
                Keep
              </Button>
            ) : null}
          </>
        ) : null}
      </ListHeader>

      {deleting.kind === "Failed" ? <ProblemText problem={deleting.problem} /> : null}

      {editor?.isOpen === true ? editor.name : null}

      {items.kind === "Loading" && listsFilms ? (
        <PlaylistSkelly label={`Loading ${title}`} />
      ) : items.kind === "Loading" && listsSongs ? (
        <SongsSkelly label={`Loading ${title}`} />
      ) : items.kind === "Loading" ? (
        <GridSkelly name="multiplex-curated-grid" shape={props.shape} label={`Loading ${title}`} />
      ) : items.kind === "Failed" ? (
        <LoadFailed what={title} problem={items.problem} onRetry={props.onRetry} />
      ) : items.items.length === 0 ? (
        <p className="text-muted-foreground text-sm">{title} is empty.</p>
      ) : listsFilms || editor?.isOpen === true ? (
        <PlaylistList
          title={title}
          items={items.items}
          edits={props.edits}
          onSelect={props.onSelect}
          onPlay={onPlay}
          onWatchTogether={props.onWatchTogether}
        />
      ) : listsSongs ? (
        <TrackList
          of="Playlist"
          label={`Songs in ${title}`}
          songs={songs}
          onPlay={(song) => onPlay?.(song, songs)}
          onSelect={props.onSelect}
        />
      ) : (
        <ul className={gridClass} data-shape={props.shape} aria-label={`${title} items`}>
          {items.items.map((item) => (
            <li key={item.ratingKey}>
              <ItemTile
                item={item}
                onSelect={(chosen) => props.onSelect(chosen, items.items)}
                onPlay={props.onPlay}
                onWatchTogether={props.onWatchTogether}
              />
            </li>
          ))}
        </ul>
      )}
    </section>
  );
}
