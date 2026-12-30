/** What the viewer has watched: marks, Continue Watching, and reading both again. */
import { Effect, Result } from "effect";
import { useRef } from "react";
import type { MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import { ProgressMarks } from "../client/progressMarks";
import type { Account } from "./account";
import type { Ready } from "./catalogCache";
import { ownerOf, owns, reinsert } from "./owner";
import type { Page } from "./page";
import type { PageCache } from "./pageCache";
import { runResult } from "./run";
import type { Notices } from "./useNotice";

export function useProgress(
  ready: Ready,
  account: Account,
  page: Pick<Page, "seen">,
  cache: PageCache,
  notices: Notices,
) {
  const { client, catalog } = ready;
  const { server } = catalog;
  /** Numbers each refresh, and the newest one shown, so a slow older answer never replaces it. */
  const refreshes = useRef({ started: 0, shown: 0 });

  /**
   * Re-read progress-bearing rows (Continue Watching, shelves) after playback or marking. `Quiet`
   * after a song, which changes none of them, so nothing on screen is out of date if it fails.
   */
  async function refresh(how: "Say" | "Quiet" = "Say") {
    cache.progressChanged();
    const id = ++refreshes.current.started;
    const owner = ownerOf(ready);
    const result = await runResult(
      Effect.all(
        [
          client.libraries(server),
          client.continueWatching(server),
          Effect.result(client.homeHubs(server)),
        ],
        { concurrency: 3 },
      ),
    );
    if (!owns(account.current(), owner) || id < refreshes.current.shown) return;
    if (Result.isFailure(result) && how === "Quiet") return;
    if (Result.isFailure(result))
      return notices.remind(
        "Refresh",
        Problem.of(result.failure, { before: "What you see may be out of date." }),
      );
    notices.settle("Refresh");
    refreshes.current.shown = id;
    const [libraries, continueWatching, hubs] = result.success;
    cache.learn([...libraries.flatMap(({ items }) => items), ...continueWatching]);
    account.changeCatalog(
      (now) => owns(now, owner),
      (now) => ({
        ...now,
        libraries,
        continueWatching,
        hubs: Result.getOrElse(hubs, () => now.hubs),
      }),
    );
  }

  /** Asks for Continue Watching alone, and reads the rest again only if something was watched. */
  async function look() {
    const owner = ownerOf(ready);
    const { removed } = account.edits;
    const before = { refreshes: refreshes.current.started, removed: removed.size };
    const result = await runResult(client.continueWatching(server));
    const now = account.current();
    // Nobody asked for this, so nobody is told that it failed: what is on screen stays.
    if (Result.isFailure(result) || now === undefined || !owns(now, owner)) return;
    // The viewer has changed something meanwhile, which this answer may not know of.
    if (refreshes.current.started !== before.refreshes || removed.size !== before.removed) return;
    if (JSON.stringify(result.success) !== JSON.stringify(now.catalog.continueWatching))
      void refresh("Quiet");
  }

  async function setWatched(item: MediaItem, watched: boolean) {
    const result = await runResult(
      watched ? client.scrobble(server, item.ratingKey) : client.unscrobble(server, item.ratingKey),
    );
    if (Result.isFailure(result))
      return notices.say(
        "Watched",
        Problem.of(result.failure, {
          before: `${item.title} was not marked ${watched ? "watched" : "unwatched"}.`,
        }),
      );
    marked(item, watched);
  }

  /** The server has taken a mark: whatever shows the title says so now, and is read again. */
  function marked(item: MediaItem, watched: boolean) {
    notices.tell("Watched", watched ? "Marked as watched" : "Marked as unwatched");
    const owner = ownerOf(ready);
    const mark = (copy: MediaItem) => ProgressMarks.marked(copy, item, watched);
    cache.mark(item, watched);
    for (const [key, copy] of page.seen) page.seen.set(key, mark(copy));
    account.changeCatalog(
      (now) => owns(now, owner),
      (now) => ({
        ...now,
        libraries: now.libraries.map((l) => ({ ...l, items: l.items.map(mark) })),
        hubs: now.hubs.map((hub) => ({ ...hub, items: hub.items.map(mark) })),
        continueWatching: now.continueWatching
          .filter((copy) => !watched || !ProgressMarks.isWithin(copy, item))
          .map(mark),
      }),
    );
    void refresh();
  }

  /**
   * Hide an item from Continue Watching. The row drops it at once; a refused removal puts only
   * this item back where it was, and says so.
   */
  async function removeFromContinueWatching(item: MediaItem) {
    const owner = ownerOf(ready);
    const { removed } = account.edits;
    const change = (update: (row: readonly MediaItem[]) => readonly MediaItem[]) =>
      account.changeCatalog(
        (now) => owns(now, owner),
        (now) => ({ ...now, continueWatching: update(now.continueWatching) }),
      );
    const index = catalog.continueWatching.findIndex((i) => i.ratingKey === item.ratingKey);
    removed.add(item.ratingKey);
    change((row) => row.filter((i) => i.ratingKey !== item.ratingKey));
    cache.noLongerInProgress(item);
    const result = await runResult(client.removeFromContinueWatching(server, item.ratingKey));
    // Taken or refused, the server says which rows it is in now.
    cache.expire();
    if (Result.isSuccess(result)) {
      notices.tell("ContinueWatching", "Removed from Continue Watching");
      return true;
    }
    removed.delete(item.ratingKey);
    if (!owns(account.current(), owner)) return false;
    if (index !== -1) change((row) => reinsert(row, item, index));
    notices.say(
      "ContinueWatching",
      Problem.of(result.failure, {
        before: `${item.title} was not removed from Continue Watching.`,
        after: "Its progress is unchanged.",
      }),
    );
    return false;
  }

  return { refresh, look, setWatched, marked, removeFromContinueWatching };
}
