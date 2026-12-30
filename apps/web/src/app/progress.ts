/** What the viewer has watched: marks, Continue Watching, and reading both again. */
import { Effect, Result } from "effect";
import { useRef } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import { ProgressMarks } from "../client/progressMarks";
import type { Account } from "./account";
import { Ready, titleOn } from "./catalogCache";
import { type Owner, owns, reinsert } from "./owner";
import type { PageCache, PageCaches } from "./pageCache";
import { runResult } from "./run";
import { isGone } from "./serverWatch";
import { UnsentPlaces } from "./unsentPlaces";
import type { Notices } from "./useNotice";

/** What can be done about watching, on each server. */
export function useProgress(
  /** As it is for Home. */
  atHome: Ready,
  account: Account,
  caches: PageCaches,
  notices: Notices,
) {
  /**
   * Numbers each refresh of a server, and the newest one shown, so a slow older answer never
   * replaces it.
   */
  const numbered = useRef(new Map<string, Refreshes>());
  return (server: VerifiedServer) => {
    const id = server.machineIdentifier;
    const refreshes = numbered.current.get(id) ?? { started: 0, shown: 0 };
    numbered.current.set(id, refreshes);
    return progressOn(server, atHome, account, caches.of(id), refreshes, notices);
  };
}

type Refreshes = { started: number; shown: number };

function progressOn(
  server: VerifiedServer,
  { client, session }: Ready,
  account: Account,
  cache: PageCache,
  refreshes: Refreshes,
  notices: Notices,
) {
  const here = server.machineIdentifier;
  const owner: Owner = { token: session.token, machineIdentifier: here };
  /** What is known of the server right now; nothing once another account is signed in. */
  function known() {
    const latest = account.current();
    return latest && owns(latest, owner) ? Ready.catalogOf(latest, here) : undefined;
  }

  /**
   * Re-read progress-bearing rows (Continue Watching, shelves) after playback or marking. `Quiet`
   * after a song, which changes none of them, so nothing on screen is out of date if it fails.
   */
  async function refresh(how: "Say" | "Quiet" = "Say") {
    if (UnsentPlaces.has(server)) await sendPlaces();
    cache.progressChanged();
    // Nobody has opened it as a whole, so there is no more of it to bring up to date.
    const whole = known();
    if (whole === undefined || whole.partial === true) return;
    const id = ++refreshes.started;
    const asked = runResult(
      Effect.all(
        [
          client.libraries(server),
          client.continueWatching(server),
          Effect.result(client.homeHubs(server)),
        ],
        { concurrency: 3 },
      ),
    );
    cache.reach.follow(asked);
    const result = await asked;
    if (known() === undefined || id < refreshes.shown) return;
    if (Result.isFailure(result) && how === "Quiet") return;
    // That the server is gone is said above the page, which reads all of this again.
    if (Result.isFailure(result) && (await isGone(cache.reach, result.failure))) return;
    if (Result.isFailure(result))
      return notices.remind(
        "Refresh",
        Problem.of(result.failure, { before: "What you see may be out of date." }),
      );
    notices.settle("Refresh");
    refreshes.shown = id;
    const [libraries, continueWatching, hubs] = result.success;
    cache.learn([...libraries.flatMap(({ items }) => items), ...continueWatching]);
    account.changeCatalog(owner, (now) => ({
      ...now,
      libraries,
      continueWatching,
      hubs: Result.getOrElse(hubs, () => now.hubs),
    }));
  }

  /** Tells the server where the viewer was in what it has not heard of, and shows that meanwhile. */
  async function sendPlaces() {
    const onto = (item: MediaItem) => UnsentPlaces.onto(server, item);
    cache.changeItems(onto);
    account.changeCatalog(owner, (now) => ({
      ...now,
      libraries: now.libraries.map((l) => ({ ...l, items: l.items.map(onto) })),
      hubs: now.hubs.map((hub) => ({ ...hub, items: hub.items.map(onto) })),
      continueWatching: now.continueWatching.map(onto),
    }));
    await UnsentPlaces.settle(client, server, cache.reach);
  }

  /** Asks for Continue Watching alone, and reads the rest again only if something was watched. */
  async function look() {
    const { removed } = account.edits;
    const before = { refreshes: refreshes.started, removed: removed.size };
    const asked = runResult(client.continueWatching(server));
    cache.reach.follow(asked);
    const result = await asked;
    const now = known();
    // Nobody asked for this, so nobody is told that it failed: what is on screen stays.
    if (Result.isFailure(result) || now === undefined) return;
    // The viewer has changed something meanwhile, which this answer may not know of.
    if (refreshes.started !== before.refreshes || removed.size !== before.removed) return;
    if (JSON.stringify(result.success) !== JSON.stringify(now.continueWatching))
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
    const mark = (copy: MediaItem) => ProgressMarks.marked(copy, item, watched);
    cache.mark(item, watched);
    account.changeCatalog(owner, (now) => ({
      ...now,
      libraries: now.libraries.map((l) => ({ ...l, items: l.items.map(mark) })),
      hubs: now.hubs.map((hub) => ({ ...hub, items: hub.items.map(mark) })),
      continueWatching: now.continueWatching
        .filter((copy) => !watched || !ProgressMarks.isWithin(copy, item))
        .map(mark),
    }));
    void refresh();
  }

  /**
   * Hide an item from Continue Watching. The row drops it at once; a refused removal puts only
   * this item back where it was, and says so.
   */
  async function removeFromContinueWatching(item: MediaItem) {
    const { removed } = account.edits;
    const change = (update: (row: readonly MediaItem[]) => readonly MediaItem[]) =>
      account.changeCatalog(owner, (now) => ({
        ...now,
        continueWatching: update(now.continueWatching),
      }));
    const index = known()?.continueWatching.findIndex((i) => i.ratingKey === item.ratingKey) ?? -1;
    const title = titleOn(here, item.ratingKey);
    removed.add(title);
    change((row) => row.filter((i) => i.ratingKey !== item.ratingKey));
    const asked = runResult(client.removeFromContinueWatching(server, item.ratingKey));
    const putBack = cache.takeOut(item, asked);
    const result = await asked;
    // Taken or refused, the server says which rows it is in now.
    cache.expire();
    if (Result.isSuccess(result)) {
      notices.tell("ContinueWatching", "Removed from Continue Watching");
      return true;
    }
    removed.delete(title);
    if (account.current()?.session.token !== owner.token) return false;
    putBack();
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
