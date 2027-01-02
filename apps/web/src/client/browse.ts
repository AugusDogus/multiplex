import { Effect, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { Lenient } from "./lenient";
import { listedRows, listingItems, type ListRow, type MediaItem, PlexTotal } from "./library";
import { pms, query } from "./pms";

/**
 * Library browsing as the server describes it: each section names its own content types, filters
 * and sorts (`Meta` from `includeMeta=1`), so Multiplex offers what this server supports instead
 * of a fixed list. Also the server's Home hubs, which are browsed the same way.
 */
const Filter = S.Struct({
  filter: S.String,
  filterType: S.String,
  key: S.String,
  title: S.String,
});
export type BrowseFilter = typeof Filter.Type;

const Sort = S.Struct({
  key: S.String,
  title: S.String,
  defaultDirection: S.optionalKey(S.String),
});
type BrowseSort = typeof Sort.Type;

/** One content type of a section: Movies; or TV Shows, Seasons and Episodes. */
export const BrowseType = S.Struct({
  /** Plex's `type=` number, when the server names one. */
  id: S.optional(S.String),
  type: S.String,
  title: S.String,
  filters: S.Array(Filter),
  sorts: S.Array(Sort),
});
export type BrowseType = typeof BrowseType.Type;

const ContentType = S.Struct({
  key: S.String,
  type: S.String,
  title: S.String,
  Filter: S.optionalKey(S.Array(Filter)),
  Sort: S.optionalKey(S.Array(Sort)),
});
const Meta = S.Struct({
  MediaContainer: S.Struct({
    Meta: S.optionalKey(S.Struct({ Type: S.optionalKey(S.Array(S.Unknown)) })),
  }),
});
const decodeType = Lenient.decoder(ContentType);

export const BrowseValue = S.Struct({
  key: S.String,
  title: S.String,
  thumb: S.optionalKey(S.String),
});
/** One value of a filter, such as a genre. */
export type BrowseValue = typeof BrowseValue.Type;
const Values = S.Struct({
  MediaContainer: S.Struct({ Directory: S.optionalKey(S.Array(S.Unknown)) }),
});
const decodeValue = Lenient.decoder(BrowseValue);

const PagedListing = S.Struct({
  MediaContainer: S.Struct({
    Metadata: S.optionalKey(S.Array(S.Unknown)),
    totalSize: PlexTotal,
  }),
});

export type BrowsePage = {
  /** What the server sent, each at its place, with any that Multiplex cannot show. */
  readonly rows: readonly ListRow[];
  readonly totalSize: number;
};

const Hubs = S.Struct({
  MediaContainer: S.Struct({ Hub: S.optionalKey(S.Array(S.Unknown)) }),
});
const decodeHub = Lenient.decoder(
  S.Struct({
    hubIdentifier: S.optionalKey(S.String),
    key: S.optionalKey(S.String),
    title: S.String,
    Metadata: S.optionalKey(S.Array(S.Unknown)),
  }),
);
/** One row of the server's Home, such as Recently Added Movies. */
export type HomeHub = {
  readonly id: string;
  readonly title: string;
  /** Lists everything in the hub; absent when the server offers no such list. */
  readonly key?: string;
  readonly items: readonly MediaItem[];
};

/** The tabs of one library. */
export const LibraryPivot = S.Literals([
  "recommended",
  "library",
  "collections",
  "playlists",
  "categories",
]);
export type LibraryPivot = typeof LibraryPivot.Type;
/** The tabs a server offers for its libraries, by section key. */
export const LibraryPivots = S.Record(S.String, S.Array(LibraryPivot));
export type LibraryPivots = typeof LibraryPivots.Type;

/** `/media/providers` says a lot more; only what names the tabs of a library is read. */
const Providers = S.Struct({
  MediaContainer: S.Struct({
    MediaProvider: S.optionalKey(S.Array(S.Unknown)),
  }),
});
const decodeProvider = Lenient.decoder(
  S.Struct({
    Feature: S.optionalKey(S.Array(S.Struct({ Directory: S.optionalKey(S.Array(S.Unknown)) }))),
  }),
);
const decodeTabbed = Lenient.decoder(
  S.Struct({ id: S.String, Pivot: S.Array(S.Struct({ id: S.String })) }),
);

type SortDirection = "asc" | "desc";
/** What the Library tab is showing. `type` and `sort` are unset until the viewer picks one. */
export type BrowseQuery = {
  readonly type?: string | undefined;
  readonly sort?: { readonly key: string; readonly direction: SortDirection } | undefined;
  readonly filters: Readonly<Record<string, string>>;
};

const reserved = new Set(["type", "sort", "includeMeta"]);
const isFilterName = (name: string) => !reserved.has(name) && !name.startsWith("X-Plex-");
const searchOf = (key: string) => new URLSearchParams(key.split("?")[1] ?? "");

const direction = (value: string | undefined): SortDirection => (value === "desc" ? "desc" : "asc");
const defaultSort = { key: "titleSort", direction: "asc" } as const;

export const BrowseQuery = {
  empty: { filters: {} } satisfies BrowseQuery,

  /** Title A to Z unless the viewer chose otherwise. */
  sortOf: (q: BrowseQuery) => q.sort ?? defaultSort,

  /** Another content type has its own filters and sorts, so both start over. */
  withType: (type: string): BrowseQuery => ({ type, filters: {} }),

  /** Choosing the active sort again turns it around; another sort starts in its own direction. */
  withSort: (q: BrowseQuery, sort: BrowseSort): BrowseQuery => {
    const current = BrowseQuery.sortOf(q);
    return {
      ...q,
      sort: {
        key: sort.key,
        direction:
          current.key === sort.key
            ? current.direction === "asc"
              ? "desc"
              : "asc"
            : direction(sort.defaultDirection),
      },
    };
  },

  /** Set a filter, or clear it when it already has this value. */
  toggled: (q: BrowseQuery, filter: string, value: string): BrowseQuery => {
    const { [filter]: current, ...rest } = q.filters;
    return { ...q, filters: current === value ? rest : { ...rest, [filter]: value } };
  },

  cleared: (q: BrowseQuery): BrowseQuery => ({ ...q, filters: {} }),

  /** A category's key is a filtered list of its section; this is the same filter. */
  ofCategory: (key: string): BrowseQuery => {
    const params = searchOf(key);
    const type = params.get("type");
    return {
      ...(type === null ? {} : { type }),
      filters: Object.fromEntries(Array.from(params).filter(([name]) => isFilterName(name))),
    };
  },

  params: (q: BrowseQuery): Record<string, string> => {
    const sort = BrowseQuery.sortOf(q);
    return {
      ...Object.fromEntries(Object.entries(q.filters).filter(([name]) => isFilterName(name))),
      ...(q.type === undefined ? {} : { type: q.type }),
      sort: sort.direction === "desc" ? `${sort.key}:desc` : sort.key,
    };
  },

  /** What the viewer changed to get from `a` to `b`, as the three menus over a library name it. */
  changed: (a: BrowseQuery, b: BrowseQuery): "Type" | "Sort" | "Filter" => {
    if (a.type !== b.type) return "Type";
    const [was, is] = [BrowseQuery.sortOf(a), BrowseQuery.sortOf(b)];
    return was.key === is.key && was.direction === is.direction ? "Filter" : "Sort";
  },

  same: (a: BrowseQuery, b: BrowseQuery) =>
    new URLSearchParams(BrowseQuery.params(a)).toString() ===
    new URLSearchParams(BrowseQuery.params(b)).toString(),
} as const;

const sectionPath = (sectionKey: string) => `/library/sections/${encodeURIComponent(sectionKey)}`;

const withParams = (path: string, params: Record<string, string | number>) =>
  `${path}${path.includes("?") ? "&" : "?"}${query(params)}`;

function list(ctx: PlexContext, server: VerifiedServer, op: string, path: string, start: number) {
  return pms(ctx, server, op, path, PagedListing).pipe(
    Effect.map((r): BrowsePage => {
      const rows = listedRows(r);
      return { rows, totalSize: r.MediaContainer.totalSize ?? start + rows.length };
    }),
  );
}

export const Browse = {
  /** Which tabs the server offers for each of its libraries. */
  pivots: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "List library tabs", "/media/providers", Providers).pipe(
      Effect.map((r): LibraryPivots =>
        Object.fromEntries(
          Lenient.each(decodeProvider, r.MediaContainer.MediaProvider)
            .flatMap((provider) => provider.Feature ?? [])
            .flatMap((feature) => Lenient.each(decodeTabbed, feature.Directory))
            .flatMap(({ id, Pivot }) => {
              const offered = LibraryPivot.literals.filter((pivot) =>
                Pivot.some((tab) => tab.id === pivot),
              );
              return offered.length === 0 ? [] : [[id, offered]];
            }),
        ),
      ),
    ),

  /** The content types a section offers, with the filters and sorts of each. */
  types: (ctx: PlexContext, server: VerifiedServer, sectionKey: string) =>
    pms(
      ctx,
      server,
      `Load browsing options for library section ${sectionKey}`,
      `${sectionPath(sectionKey)}/all?${query({
        includeMeta: 1,
        "X-Plex-Container-Start": 0,
        "X-Plex-Container-Size": 0,
      })}`,
      Meta,
    ).pipe(
      Effect.map((r): readonly BrowseType[] =>
        Lenient.each(decodeType, r.MediaContainer.Meta?.Type)
          // Folders list directories, not titles.
          .filter((type) => type.type !== "folder")
          .map((type) => ({
            id: searchOf(type.key).get("type") ?? undefined,
            type: type.type,
            title: type.title,
            filters: type.Filter ?? [],
            sorts: type.Sort ?? [],
          })),
      ),
    ),

  /** The values of one filter, from the key the server gave it. */
  values: (ctx: PlexContext, server: VerifiedServer, filter: BrowseFilter) =>
    pms(ctx, server, `List values for ${filter.title}`, filter.key, Values).pipe(
      Effect.map((r) => Lenient.each(decodeValue, r.MediaContainer.Directory)),
    ),

  /** Genre tiles for a section. Servers without them answer 404, which is none. */
  categories: (ctx: PlexContext, server: VerifiedServer, sectionKey: string) =>
    pms(
      ctx,
      server,
      `List categories in library section ${sectionKey}`,
      `${sectionPath(sectionKey)}/categories`,
      Values,
    ).pipe(
      Effect.map((r) => Lenient.each(decodeValue, r.MediaContainer.Directory)),
      Effect.catchTag("HttpStatusError", (error) =>
        error.status === 404 ? Effect.succeed<readonly BrowseValue[]>([]) : Effect.fail(error),
      ),
    ),

  page: (
    ctx: PlexContext,
    server: VerifiedServer,
    sectionKey: string,
    options: { readonly start: number; readonly size: number; readonly query: BrowseQuery },
  ) =>
    list(
      ctx,
      server,
      `List library section ${sectionKey}`,
      withParams(`${sectionPath(sectionKey)}/all`, {
        ...BrowseQuery.params(options.query),
        "X-Plex-Container-Start": options.start,
        "X-Plex-Container-Size": options.size,
      }),
      options.start,
    ),

  /** The rows Plex puts on Home, in its order. Continue Watching is loaded on its own. */
  homeHubs: (ctx: PlexContext, server: VerifiedServer, count = 24) =>
    pms(ctx, server, "Load Home", `/hubs?${query({ count, includeMeta: 1 })}`, Hubs).pipe(
      Effect.map((r): readonly HomeHub[] =>
        Lenient.each(decodeHub, r.MediaContainer.Hub).flatMap((hub) => {
          const { hubIdentifier, key, title, Metadata } = hub;
          const id = hubIdentifier ?? title;
          // Playlists open from their library's tab, not from Home.
          const items = listingItems({ MediaContainer: { Metadata: Metadata ?? [] } }).filter(
            (item) => item.type !== "playlist",
          );
          if (items.length === 0 || /continue|ondeck|inprogress/i.test(id)) return [];
          return [{ id, title, ...(key === undefined ? {} : { key }), items }];
        }),
      ),
      Effect.catchTag("HttpStatusError", (error) =>
        error.status === 404 ? Effect.succeed<readonly HomeHub[]>([]) : Effect.fail(error),
      ),
    ),

  /** Everything in a hub, a page at a time. */
  hubPage: (
    ctx: PlexContext,
    server: VerifiedServer,
    key: string,
    options: { readonly start: number; readonly size: number },
  ) =>
    list(
      ctx,
      server,
      "List a Home row",
      withParams(key, {
        "X-Plex-Container-Start": options.start,
        "X-Plex-Container-Size": options.size,
      }),
      options.start,
    ),
} as const;
