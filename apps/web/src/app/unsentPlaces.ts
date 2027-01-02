/** Where the viewer was in titles whose server could not be told, until it is known to have it. */
import { Result, Schema as S } from "effect";
import type { VerifiedServer } from "../client/discovery";
import { HttpStatusError, ItemNotFound } from "../client/errors";
import { Farewells } from "../client/farewells";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { runResult } from "./run";
import { alwaysThere, type Reachability } from "./serverWatch";
import { Storage } from "./storage";

const UnsentPlace = S.Struct({
  /** The account or profile, by its number that never changes. */
  viewer: S.String,
  /** The server's machine identifier. */
  server: S.String,
  ratingKey: S.String,
  key: S.String,
  timeMs: S.Finite,
  durationMs: S.Finite,
  watchedAtMs: S.Finite,
  /** Whether that is the end of it, for Plex. */
  finished: S.Boolean,
  /** The last that the server is known to have had of this viewer's own. */
  known: S.Struct({ offsetMs: S.Finite, viewCount: S.Finite }),
});
export type UnsentPlace = typeof UnsentPlace.Type;
const decode = S.decodeUnknownResult(S.fromJsonString(S.Array(UnsentPlace)));

/** The oldest go first. */
const limit = 50;
/** How much two reports of one place can differ, and how much the clocks of two machines. */
const samePlaceMs = 1_000;
const clocksMs = 60_000;
/** Where Plex counts a view, unless the server's owner chose another point. */
const countsFrom = (item: MediaItem) => (item.type === "track" ? 0.991 : 0.9);

/** The profile that this tab is signed in as. Another tab can be somebody else. */
let viewer: string | undefined;
/** The players that are open. */
const players = new Set<symbol>();

const all = (): readonly UnsentPlace[] => {
  const saved = Storage.unsentPlaces();
  const places = saved === null ? undefined : decode(saved);
  return places !== undefined && Result.isSuccess(places) ? places.success : [];
};
const isOf =
  (server: VerifiedServer, ratingKey?: string, whose = viewer) =>
  (place: UnsentPlace): boolean =>
    place.viewer === whose &&
    place.server === server.machineIdentifier &&
    (ratingKey === undefined || place.ratingKey === ratingKey);
const find = (server: VerifiedServer, ratingKey: string, whose = viewer) =>
  all().find(isOf(server, ratingKey, whose));

function save(places: readonly UnsentPlace[]) {
  const kept = places.slice(-limit);
  Storage.saveUnsentPlaces(kept.length === 0 ? null : JSON.stringify(kept));
}

/** Lets go of `place`, unless the viewer has gone on since. */
const forget = ({ viewer: whose, server, ratingKey, watchedAtMs }: UnsentPlace) =>
  save(
    all().filter(
      (place) =>
        place.viewer !== whose ||
        place.server !== server ||
        place.ratingKey !== ratingKey ||
        place.watchedAtMs !== watchedAtMs,
    ),
  );

const near = (a: number, b: number) => Math.abs(a - b) <= samePlaceMs;

/** What to do about `place`, now that the server says what it has of the title. */
function verdict(place: UnsentPlace, now: MediaItem): "Send" | "Arrived" | "Newer" {
  const { known, finished } = place;
  const offsetMs = now.viewOffset ?? 0;
  const viewCount = now.viewCount ?? 0;
  if (finished ? viewCount > known.viewCount : offsetMs > 0 && near(offsetMs, place.timeMs))
    return "Arrived";
  if (viewCount === known.viewCount && near(offsetMs, known.offsetMs)) return "Send";
  // It was watched or marked elsewhere. Without a time, or with one that is as good as the same,
  // that counts as the newer one: a place lost is better than one overwritten.
  const viewedAtMs = (now.lastViewedAt ?? Infinity) * 1000;
  return viewedAtMs + clocksMs < place.watchedAtMs ? "Send" : "Newer";
}

let settling: Promise<boolean> | undefined;

async function settle(client: WebClient, server: VerifiedServer, reach: Reachability) {
  let sent = false;
  for (const place of all().filter(isOf(server))) {
    // Hearing that something has stopped, PMS ends whatever else it sends to the same viewer.
    if (players.size > 0) return sent;
    const { ratingKey, key, timeMs, durationMs } = place;
    const asked = runResult(client.details(server, ratingKey));
    reach.follow(asked);
    // One after the other, for the same reason.
    // oxlint-disable-next-line no-await-in-loop
    const item = await asked;
    if (Result.isFailure(item)) {
      const { failure } = item;
      const isGone =
        failure instanceof ItemNotFound ||
        (failure instanceof HttpStatusError && failure.status === 404);
      if (!isGone) return sent;
      forget(place);
      continue;
    }
    if (verdict(place, item.success) !== "Send") {
      forget(place);
      continue;
    }
    if (players.size > 0) return sent;
    const told = runResult(
      place.finished
        ? // One view. A report from the end on its own would count none.
          client.scrobble(server, ratingKey)
        : client.timeline(server, { ratingKey, key, state: "stopped", timeMs, durationMs }),
    );
    Farewells.add(told);
    // oxlint-disable-next-line no-await-in-loop
    if (Result.isFailure(await told)) return sent;
    forget(place);
    sent = true;
  }
  return sent;
}

export const UnsentPlaces = {
  /** Whose places these are from now on, in this tab. */
  of: (user: string | undefined) => {
    viewer = user;
  },

  /** Who is signed in now. A player that opens stays theirs, whoever comes before it has closed. */
  viewer: () => viewer,

  /** A player is open. The answer says that it is not any more. */
  playing: () => {
    const player = Symbol("player");
    players.add(player);
    return () => void players.delete(player);
  },

  /**
   * Keeps where the viewer is, before that is sent: a page that closes never hears whether it has
   * arrived. `item` is the title as the player opened it.
   */
  keep: (
    server: VerifiedServer,
    item: MediaItem,
    at: {
      readonly timeMs: number;
      readonly durationMs: number;
      readonly watchedAtMs: number;
      /** The last place that the server took from this player. */
      readonly reportedMs: number | undefined;
    },
    whose = viewer,
  ) => {
    if (viewer === undefined || whose === undefined) return;
    const { ratingKey, key } = item;
    const { timeMs, durationMs, watchedAtMs, reportedMs } = at;
    const finished = durationMs > 0 && timeMs >= durationMs * countsFrom(item);
    // A song starts over, so only a whole one is news.
    if (!finished && Library.isShortSong(item)) return;
    const older = find(server, ratingKey, whose);
    // A report from earlier can fail later.
    if (older !== undefined && older.watchedAtMs > watchedAtMs) return;
    const before = older?.known ?? {
      offsetMs: item.viewOffset ?? 0,
      viewCount: item.viewCount ?? 0,
    };
    const place: UnsentPlace = {
      viewer: whose,
      server: server.machineIdentifier,
      ratingKey,
      key,
      timeMs,
      durationMs,
      watchedAtMs,
      finished,
      known: reportedMs === undefined ? before : { ...before, offsetMs: reportedMs },
    };
    save([...all().filter((other) => !isOf(server, ratingKey, whose)(other)), place]);
  },

  /** The server has taken a report of the title from `watchedAtMs`, so it knows better. */
  arrived: (server: VerifiedServer, ratingKey: string, watchedAtMs: number, whose = viewer) => {
    const place = find(server, ratingKey, whose);
    if (place !== undefined && place.watchedAtMs <= watchedAtMs) forget(place);
  },

  has: (server: VerifiedServer) => all().some(isOf(server)),

  /** `item` as it will be once the server has been told, or itself. */
  onto: (server: VerifiedServer, item: MediaItem): MediaItem => {
    const place = find(server, item.ratingKey);
    if (place === undefined) return item;
    const { viewOffset: _, ...rest } = item;
    return place.finished
      ? { ...rest, viewCount: place.known.viewCount + 1 }
      : { ...rest, viewOffset: place.timeMs };
  },

  /**
   * Tells the server what it was not told, unless it has it already or has something newer. Answers
   * whether that changed anything there. What does not get there waits for the next time.
   */
  settle: (
    client: WebClient,
    server: VerifiedServer,
    reach: Reachability = alwaysThere,
  ): Promise<boolean> => {
    // Two at once could count one view twice.
    const mine: Promise<boolean> = (settling ?? Promise.resolve(false))
      .then(() => settle(client, server, reach))
      .finally(() => {
        if (settling === mine) settling = undefined;
      });
    settling = mine;
    return mine;
  },
} as const;
