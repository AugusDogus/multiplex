/** Which episode a show or season goes on with. */
import { Effect } from "effect";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";

/** The Continue Watching episode a show's own page resumes, if there is one. */
export function resumeEpisode(
  show: MediaItem,
  continueWatching: readonly MediaItem[],
): MediaItem | undefined {
  if (show.type !== "show") return undefined;
  return continueWatching.find(
    (i) => i.type === "episode" && i.grandparentRatingKey === show.ratingKey,
  );
}

/**
 * What Play starts. A show or season plays its first unwatched episode, else its first one; a
 * show already in Continue Watching picks up there.
 */
export const nextEpisode = (client: WebClient, server: VerifiedServer, item: MediaItem) =>
  client.children(server, item.ratingKey).pipe(
    Effect.flatMap((children) => {
      if (item.type === "season") return Effect.succeed(firstToWatch(children));
      const season = defaultSeason(children);
      return season === undefined
        ? Effect.succeed(undefined)
        : client.children(server, season.ratingKey).pipe(Effect.map(firstToWatch));
    }),
  );

export const firstToWatch = (episodes: readonly MediaItem[]) => {
  const playable = episodes.filter(Library.isPlayable);
  return playable.find((episode) => !Library.isWatched(episode)) ?? playable[0];
};

/** The season to open first: the earliest one with something left to watch. */
export function defaultSeason(seasons: readonly MediaItem[]) {
  return seasons.find((s) => !Library.isWatched(s) && s.index !== 0) ?? seasons[0];
}
