import { Effect } from "effect";
import type { BrowseType } from "~/client/browse";
import { BrowseQuery } from "~/client/browse";
import { ClientIdentity, Endpoints } from "~/client/config";
import type { VerifiedServer } from "~/client/discovery";
import { createWebClient, type WebClient } from "~/client/index";
import type { Collection, MediaItem } from "~/client/library";
import { demoFilms, picturePath } from "./films";

const pictures = import.meta.glob<string>("./films/*.webp", {
  eager: true,
  import: "default",
  query: "?url",
});

/** Every picture of the demo by the path its film names. */
const files = new Map(
  demoFilms.flatMap(({ ratingKey: slug }) => [
    [picturePath(slug, "poster"), pictures[`./films/${slug}.webp`]],
    [picturePath(slug, "wide"), pictures[`./films/${slug}-wide.webp`]],
  ]),
);

export const demoServer: VerifiedServer = {
  machineIdentifier: "demo",
  name: "attic",
  uri: "https://demo.invalid",
  accessToken: "",
  local: true,
  relay: false,
};

const caminandes: Collection = {
  ratingKey: "caminandes",
  key: "/library/collections/caminandes",
  title: "Caminandes",
  thumb: picturePath("caminandes-3", "poster"),
  childCount: 2,
};

const movies: BrowseType = {
  id: "1",
  type: "movie",
  title: "Movies",
  filters: [],
  sorts: [
    { key: "titleSort", title: "Title", defaultDirection: "asc" },
    { key: "year", title: "Year", defaultDirection: "desc" },
    { key: "duration", title: "Duration", defaultDirection: "desc" },
  ],
};

const genreOf = (film: MediaItem) => film.Genre?.[0]?.tag ?? "";

function sorted(films: readonly MediaItem[], query: BrowseQuery) {
  const { key, direction } = BrowseQuery.sortOf(query);
  const order = films.toSorted((a, b) =>
    key === "year"
      ? (a.year ?? 0) - (b.year ?? 0)
      : key === "duration"
        ? (a.duration ?? 0) - (b.duration ?? 0)
        : a.title.localeCompare(b.title),
  );
  return direction === "desc" ? order.toReversed() : order;
}

/**
 * The app's own client with twelve films behind it instead of a server. What the demo opens is
 * answered here, and nothing in it asks for anything else.
 */
export function createDemoClient(): WebClient {
  let films = demoFilms;
  const found = (ratingKey: string) => {
    const film = films.find((one) => one.ratingKey === ratingKey);
    return film === undefined
      ? Effect.die(`The demo has no film ${ratingKey}.`)
      : Effect.succeed(film);
  };
  const watch = (ratingKey: string, viewCount: number) =>
    Effect.sync(() => {
      films = films.map(({ viewOffset, ...film }) =>
        film.ratingKey === ratingKey
          ? { ...film, viewCount }
          : { ...film, ...(viewOffset === undefined ? {} : { viewOffset }) },
      );
    });
  const live = createWebClient({
    endpoints: Endpoints.live(),
    identity: ClientIdentity.make("demo"),
  });
  return {
    ...live,
    image: (_server, href) =>
      Effect.promise(async () => {
        const file = files.get(new URL(href).searchParams.get("url") ?? "");
        const answer = file === undefined ? undefined : await fetch(file).catch(() => undefined);
        return answer?.ok ? answer.blob() : new Blob();
      }),
    page: (_server, _section, { query }) =>
      Effect.sync(() => {
        const { genre } = query.filters;
        const items = sorted(
          films.filter((film) => genre === undefined || genreOf(film) === genre),
          query,
        );
        const rows = items.map((item) => ({ kind: "Title", item }) as const);
        return { rows, totalSize: rows.length };
      }),
    browseTypes: () => Effect.succeed([movies]),
    sectionHubs: () =>
      Effect.sync(() => [
        {
          id: "continue",
          title: "Continue Watching",
          items: films.filter((film) => film.viewOffset !== undefined),
        },
        { id: "added", title: "Recently Added", items: films },
      ]),
    collections: () => Effect.succeed([caminandes]),
    collectionItems: () =>
      Effect.sync(() => films.filter((film) => film.title.startsWith("Caminandes"))),
    playlists: () => Effect.succeed([]),
    categories: () =>
      Effect.succeed(
        [...new Set(films.map(genreOf))]
          .toSorted()
          .map((genre) => ({ key: `?${new URLSearchParams({ genre })}`, title: genre })),
      ),
    details: (_server, ratingKey) => found(ratingKey),
    item: (_server, key) => found(key.split("/").at(-1) ?? ""),
    children: () => Effect.succeed([]),
    scrobble: (_server, ratingKey) => watch(ratingKey, 1),
    unscrobble: (_server, ratingKey) => watch(ratingKey, 0),
  };
}
