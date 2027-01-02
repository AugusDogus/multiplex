/**
 * Descriptive metadata and library browsing, shaped as Plex Media Server sends them. Lists carry
 * genres and ratings only; credits come with an item's own `/library/metadata/:id`, so a client
 * that never loads the full item shows no cast here, just as it would show a short one on Plex.
 */
import { logoOf } from "./catalog";

const genres = ["Action", "Animation", "Comedy", "Drama", "Mystery", "Science Fiction"] as const;
const contentRatings = ["PG", "PG-13", "R"] as const;
const cast = [
  ["Ana Reyes", "Captain"],
  ["Tom Okafor", "Engineer"],
  ["Priya Shah", "Navigator"],
  ["Jun Mori", "Medic"],
  ["Lena Falk", "The Voice"],
  ["Sam Cole", "Pilot"],
  ["Ines Duarte", "Archivist"],
  ["Noah Birk", "Cook"],
] as const;

interface Entry {
  readonly ratingKey: string;
  readonly type: string;
  readonly parentRatingKey?: string;
  readonly grandparentRatingKey?: string;
  readonly year?: number;
  readonly thumb?: string;
}

const described = new Set(["movie", "show", "season", "episode"]);
const seed = (entry: Entry) => Number(entry.ratingKey);
const genresOf = (entry: Entry) =>
  [
    genres[seed(entry) % genres.length] ?? genres[0],
    genres[(seed(entry) + 2) % genres.length] ?? genres[0],
  ].map((tag) => ({ id: genres.indexOf(tag) + 1, tag }));
const contentRatingOf = (entry: Entry) =>
  contentRatings[seed(entry) % contentRatings.length] ?? contentRatings[0];

/** What every list row carries. */
export function describe(entry: Entry) {
  if (!described.has(entry.type)) return {};
  return {
    summary:
      "A quiet crew answers a signal from the edge of the system and finds something that has been waiting for them.",
    contentRating: contentRatingOf(entry),
    studio: "Multiplex Pictures",
    audienceRating: 8.7,
    Genre: genresOf(entry),
    // Backdrops reuse the poster, so pages that lay text over one can be checked.
    ...(entry.thumb === undefined ? {} : { art: entry.thumb }),
    // One title has its name as artwork; the others show what a page does without.
    ...(entry.ratingKey === "102"
      ? { Image: [{ alt: "Afterglow", type: "clearLogo", url: logoOf(entry.ratingKey) }] }
      : {}),
    ...(entry.year === undefined ? {} : { originallyAvailableAt: `${entry.year}-06-15` }),
  };
}

/** Whether a title has this member of the cast. The first is in everything, the others in half. */
const appearsIn = (entry: Entry, index: number) =>
  entry.type === "show" || index % 2 === 0 || (seed(entry) + (index >> 1)) % 2 === 0;
const actorId = (index: number) => index + 10;

/** What only an item's own metadata carries. */
export function credit(entry: Entry, items: readonly Entry[]) {
  if (!described.has(entry.type)) return {};
  const seasons = items.filter((i) => i.parentRatingKey === entry.ratingKey);
  const episodes = items.filter(
    (i) => i.type === "episode" && i.grandparentRatingKey === entry.ratingKey,
  );
  return {
    Director: [director],
    Writer: [{ id: 2, tag: "Eli Hart" }],
    Role: cast.flatMap(([tag, role], index) =>
      appearsIn(entry, index)
        ? [{ id: actorId(index), filter: `actor=${actorId(index)}`, tag, role }]
        : [],
    ),
    ...(entry.type === "show" ? { childCount: seasons.length, leafCount: episodes.length } : {}),
    ...(entry.type === "season" ? { leafCount: seasons.length } : {}),
  };
}

const director = { id: 1, tag: "Mara Voss" };

/** Search lists a person once for each library they are in, under what they do there. */
export function peopleFound(
  query: string,
  libraries: readonly {
    readonly key: string;
    readonly title: string;
    readonly items: readonly Entry[];
  }[],
  limit: number,
) {
  const entries = (
    type: "actor" | "director",
    id: number,
    tag: string,
    isIn: (e: Entry) => boolean,
  ) =>
    tag.toLowerCase().includes(query)
      ? libraries
          .map((library) => ({ library, count: library.items.filter(isIn).length }))
          .filter(({ count }) => count > 0)
          .map(({ library: { key, title }, count }) => ({
            key: `/library/sections/${key}/all?${type}=${id}`,
            librarySectionID: Number(key),
            librarySectionKey: `/library/sections/${key}`,
            librarySectionTitle: title,
            type: "tag",
            id,
            filter: `${type}=${id}`,
            tag,
            count,
          }))
      : [];
  const hubs = [
    {
      type: "actor",
      title: "Actors",
      Directory: cast.flatMap(([tag], index) =>
        entries("actor", actorId(index), tag, (entry) => appearsIn(entry, index)),
      ),
    },
    {
      type: "director",
      title: "Directors",
      Directory: entries("director", director.id, director.tag, () => true),
    },
  ];
  return hubs
    .filter(({ Directory }) => Directory.length > 0)
    .map(({ Directory, ...hub }) => {
      const listed = Directory.slice(0, limit);
      return { ...hub, size: listed.length, Directory: listed };
    });
}

const decadeOf = (year: number) => String(Math.floor(year / 10) * 10);

const typeNames = new Map([
  ["1", "movie"],
  ["2", "show"],
  ["3", "season"],
  ["4", "episode"],
  ["8", "artist"],
  ["9", "album"],
  ["10", "track"],
]);

/** What a library lists when it is not asked for a type: shows and artists, not what is in them. */
const mainTypes = new Set(["show", "artist"]);

/** Keeps the rows a `/library/sections/:id/all` query asks for. */
export function rowFilter(q: URLSearchParams, sectionType?: string) {
  const main = sectionType !== undefined && mainTypes.has(sectionType) ? sectionType : undefined;
  const type = typeNames.get(q.get("type") ?? "") ?? main;
  const genre = q.get("genre");
  const year = q.get("year");
  const decade = q.get("decade");
  const wantedDirector = q.get("director");
  const actor = q.get("actor");
  const contentRating = q.get("contentRating");
  const unwatched = q.get("unwatched") === "1" || q.get("unwatchedLeaves") === "1";
  type Watched = { viewCount?: number; leafCount?: number; viewedLeafCount?: number };
  /** A show or season is watched through its episodes; it carries no view count of its own. */
  const watched = ({ viewCount = 0, leafCount, viewedLeafCount = 0 }: Watched) =>
    leafCount === undefined ? viewCount > 0 : viewedLeafCount >= leafCount;
  return (entry: Entry & Readonly<Watched>) =>
    (type === undefined || entry.type === type) &&
    (genre === null || genresOf(entry).some((g) => String(g.id) === genre)) &&
    (year === null || String(entry.year) === year) &&
    (decade === null || (entry.year !== undefined && decadeOf(entry.year) === decade)) &&
    (wantedDirector === null || wantedDirector === String(director.id)) &&
    (actor === null ||
      cast.some((_, index) => String(actorId(index)) === actor && appearsIn(entry, index))) &&
    (contentRating === null || contentRatingOf(entry) === contentRating) &&
    (!unwatched || !watched(entry));
}

const sorts = [
  ["titleSort", "Title", "asc"],
  ["year", "Year", "desc"],
  ["originallyAvailableAt", "Release Date", "desc"],
  ["rating", "Critic Rating", "desc"],
  ["addedAt", "Date Added", "desc"],
  ["lastViewedAt", "Date Viewed", "desc"],
  ["duration", "Duration", "desc"],
] as const;

/** `Meta` for `includeMeta=1`: the filters and sorts a section offers for each type it holds. */
export function browseMeta(sectionKey: string, sectionType: string) {
  const types =
    sectionType === "movie"
      ? [["1", "movie", "Movies"] as const]
      : sectionType === "show"
        ? [
            ["2", "show", "TV Shows"] as const,
            ["3", "season", "Seasons"] as const,
            ["4", "episode", "Episodes"] as const,
          ]
        : sectionType === "artist"
          ? [
              ["8", "artist", "Artists"] as const,
              ["9", "album", "Albums"] as const,
              ["10", "track", "Tracks"] as const,
            ]
          : [];
  return {
    Type: types.map(([key, type, title], index) => ({
      key: `/library/sections/${sectionKey}/all?type=${key}`,
      type,
      title,
      active: index === 0,
      Filter: [
        ["genre", "string", "Genre"],
        ["year", "integer", "Year"],
        ["decade", "integer", "Decade"],
        ["contentRating", "string", "Content Rating"],
        ["director", "tag", "Director"],
        [type === "show" ? "unwatchedLeaves" : "unwatched", "boolean", "Unwatched"],
      ].map(([filter, filterType, name]) => ({
        filter,
        filterType,
        key: `/library/sections/${sectionKey}/${filter}?type=${key}`,
        title: name,
        type: "filter",
      })),
      Sort: sorts.map(([sort, name, direction]) => ({
        key: sort,
        title: name,
        defaultDirection: direction,
        descKey: `${sort}:desc`,
        ...(sort === "titleSort" ? { default: "asc" } : {}),
      })),
    })),
  };
}

/** `/library/sections/:id/{genre,year,decade,contentRating,director,categories}`: the values rows can be filtered by. */
export function browseValues(sectionKey: string, name: string, entries: readonly Entry[]) {
  const all = `/library/sections/${sectionKey}/all`;
  const used = genres.flatMap((tag, index) => {
    const first = entries.find((entry) => genresOf(entry).some((g) => g.tag === tag));
    return first ? [{ id: String(index + 1), tag, first }] : [];
  });
  switch (name) {
    case "genre":
      return used.map(({ id, tag }) => ({
        key: id,
        fastKey: `${all}?genre=${id}`,
        title: tag,
        type: "genre",
      }));
    case "categories":
      return used.map(({ id, tag, first }) => ({
        key: `${all}?genre=${id}`,
        title: tag,
        type: "directory",
        thumb: `/library/metadata/${first.ratingKey}/thumb/1700000000`,
      }));
    case "year":
      return Array.from(new Set(entries.flatMap((entry) => entry.year ?? [])))
        .toSorted((a, b) => b - a)
        .map((year) => ({
          key: String(year),
          fastKey: `${all}?year=${year}`,
          title: String(year),
          type: "year",
        }));
    case "decade":
      return Array.from(
        new Set(entries.flatMap((entry) => (entry.year ? decadeOf(entry.year) : []))),
      )
        .toSorted()
        .toReversed()
        .map((decade) => ({
          key: decade,
          fastKey: `${all}?decade=${decade}`,
          title: `${decade}s`,
          type: "decade",
        }));
    case "director":
      return [{ key: "1", fastKey: `${all}?director=1`, title: "Mara Voss", type: "director" }];
    case "contentRating":
      return contentRatings
        .filter((rating) => entries.some((entry) => contentRatingOf(entry) === rating))
        .map((rating) => ({
          key: rating,
          fastKey: `${all}?contentRating=${rating}`,
          title: rating,
          type: "contentRating",
        }));
    default:
      return undefined;
  }
}
