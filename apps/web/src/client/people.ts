/** People that search finds. Plex lists each once for every library that knows them. */
import { Result, Schema as S } from "effect";

/** Somebody search found on one server. */
export type FoundPerson = {
  readonly name: string;
  /** The server's number for them, by which their page finds all they are in. Directors have none. */
  readonly id: string | undefined;
  /** What lists the titles they are in, in the first of the libraries. */
  readonly path: string;
  readonly picture: string | undefined;
  readonly libraries: readonly string[];
};

const decodeEntry = S.decodeUnknownResult(
  S.Struct({
    tag: S.String,
    key: S.String,
    thumb: S.optionalKey(S.String),
    librarySectionTitle: S.optionalKey(S.String),
  }),
);
const actorIn = /[?&]actor=(\d{1,20})(?:&|$)/;

export const People = {
  /** The search hubs that list people. Others, such as genres, list what is not a person. */
  hubs: new Set(["actor", "director"]),

  /** Each person once, with all their libraries. Entries that lead nowhere are left out. */
  each: (entries: readonly unknown[]): readonly FoundPerson[] => {
    const found = new Map<string, FoundPerson>();
    for (const entry of entries) {
      const decoded = decodeEntry(entry);
      if (Result.isFailure(decoded)) continue;
      const { tag, key, thumb, librarySectionTitle: library } = decoded.success;
      const id = actorIn.exec(key)?.[1];
      const known = found.get(id ?? key);
      const libraries = known?.libraries ?? [];
      found.set(id ?? key, {
        name: known?.name ?? tag,
        id,
        path: known?.path ?? key,
        picture: known?.picture ?? thumb,
        libraries:
          library === undefined || libraries.includes(library)
            ? libraries
            : [...libraries, library],
      });
    }
    return Array.from(found.values());
  },
} as const;
