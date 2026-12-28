import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { Result, Schema as S } from "effect";
import { movie } from "./catalog";

const Film = S.Struct({
  title: S.NonEmptyString,
  year: S.Int,
  seconds: S.Int.check(S.isGreaterThan(0)),
  summary: S.String,
  director: S.String,
  /** Pictures in the folder: a 2:3 poster and a 16:9 backdrop. */
  poster: S.NonEmptyString,
  art: S.NonEmptyString,
  /** A folder of two-second MPEG-TS segments named 0.ts, 1.ts and so on. */
  video: S.optionalKey(S.NonEmptyString),
  /** Seconds already watched, which puts it in Continue Watching. */
  resume: S.optionalKey(S.Int.check(S.isGreaterThan(0))),
});
const decode = S.decodeUnknownResult(S.fromJsonString(S.NonEmptyArray(Film)));
const segment = /^\d+\.ts$/;

/** Films with artwork of their own in place of the made-up movies. The README has the format. */
export type Films = ReturnType<typeof readFilms>;

/** Reads `films.json` and what it names from a folder. A mistake there stops the emulator. */
export function readFilms(folder: string) {
  const file = join(folder, "films.json");
  const decoded = decode(readFileSync(file, "utf8"));
  if (Result.isFailure(decoded))
    throw new Error(`${file} is not a list of films: ${decoded.failure.message}`);
  const films = new Map(
    decoded.success.map((film, index) => {
      const video = film.video === undefined ? undefined : join(folder, film.video);
      const segments =
        video === undefined ? 0 : readdirSync(video).filter((name) => segment.test(name)).length;
      return [String(101 + index), { ...film, video, segments }] as const;
    }),
  );
  return {
    has: (id: string) => films.has(id),
    /** As library entries. They carry no rating, since these are real films and nobody rated them. */
    entries: Array.from(films, ([id, film]) => {
      const { rating: _, ...entry } = movie(id, film.title, film.year, 0, 1750000000 - Number(id));
      const duration = film.seconds * 1000;
      return {
        ...entry,
        duration,
        Media: entry.Media.map((media) => ({
          ...media,
          duration,
          Part: media.Part.map((part) => ({ ...part, duration })),
        })),
        summary: film.summary,
        art: `/library/metadata/${id}/art/1700000000`,
        Director: [{ id: 1, tag: film.director }],
      };
    }),
    resumed: Array.from(films).flatMap(([id, { resume }]) =>
      resume === undefined ? [] : [{ id, viewOffset: resume * 1000 }],
    ),
    /** The file behind `/library/metadata/:id/thumb/…` or `…/art/…`. */
    picture: (path: string) => {
      const [, id = "", kind] = /^\/library\/metadata\/(\d+)\/(thumb|art)\//.exec(path) ?? [];
      const film = films.get(id);
      return film && join(folder, kind === "art" ? film.art : film.poster);
    },
    /** How many segments the film behind a transcoder's `path` has, if it has video. */
    stream: (path: string | null) => {
      const id = /^\/library\/metadata\/(\d+)$/.exec(path ?? "")?.[1] ?? "";
      const segments = films.get(id)?.segments ?? 0;
      return segments > 0 ? { id, segments } : undefined;
    },
    segment: (path: string) => {
      const [, id = "", name = ""] = /^\/video\/films\/(\d+)\/(\d+\.ts)$/.exec(path) ?? [];
      const video = films.get(id)?.video;
      return video === undefined ? undefined : Bun.file(join(video, name));
    },
  };
}
