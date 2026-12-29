import { Effect } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import {
  Library,
  type LibrarySection,
  Listing,
  listingItems,
  type MediaItem,
  type MetadataRole,
} from "./library";
import { pms, query } from "./pms";

/** What a server has with one person in it. */
export type Appearances = {
  readonly movies: readonly MediaItem[];
  readonly shows: readonly MediaItem[];
  /** Only for somebody who is in no movie or show as a whole, such as a guest in one episode. */
  readonly episodes: readonly MediaItem[];
};

/** Plex's numbers for the types of titles. */
const types = { movie: 1, show: 2, episode: 4 } as const;
const actorFilter = /^actor=(\d{1,20})$/;

export const Cast = {
  /** The server's number for a member of a cast, by which it lists what else they are in. */
  idOf: (role: MetadataRole): string | undefined =>
    actorFilter.exec(role.filter ?? "")?.[1] ??
    (role.id === undefined ? undefined : String(role.id)),

  /** Everything with the person in it, in every library of movies and shows, newest first. */
  appearances: (
    ctx: PlexContext,
    server: VerifiedServer,
    person: string,
    libraries: readonly LibrarySection[],
  ) => {
    const list = (kind: LibrarySection["kind"], type: keyof typeof types) =>
      Effect.forEach(
        libraries.filter((library) => library.kind === kind),
        ({ section }) =>
          pms(
            ctx,
            server,
            `List what person ${person} is in`,
            `/library/sections/${encodeURIComponent(section.key)}/all?${query({
              type: types[type],
              actor: person,
              sort: "originallyAvailableAt:desc",
            })}`,
            Listing,
          ).pipe(Effect.map(listingItems)),
        { concurrency: 4 },
      ).pipe(Effect.map((lists) => lists.flat()));
    return Effect.gen(function* () {
      const [movies, shows] = yield* Effect.all([list("movies", "movie"), list("tv", "show")], {
        concurrency: 2,
      });
      const episodes = movies.length + shows.length > 0 ? [] : yield* list("tv", "episode");
      return { movies, shows, episodes } satisfies Appearances;
    });
  },

  /** Their picture, which only the full copy of a title they are in has. */
  picture: (ctx: PlexContext, server: VerifiedServer, person: string, title: MediaItem) =>
    Library.details(ctx, server, title.ratingKey).pipe(
      Effect.map((item) => item.Role?.find((role) => Cast.idOf(role) === person)?.thumb),
    ),
} as const;
