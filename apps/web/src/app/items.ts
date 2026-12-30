/** Opening the page of a film, show or anything else a server has. */
import { Result } from "effect";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import { Watchlist, type WatchlistEntry } from "../client/watchlist";
import type { Ready } from "./catalogCache";
import type { Navigation } from "./navigation";
import type { Page, Stage } from "./page";
import type { PageCaches } from "./pageCache";
import { Route } from "./router";
import { runResult } from "./run";
import { isGone, isUnanswered } from "./serverWatch";
import type { Notices } from "./useNotice";

export function itemPages(
  { client, catalog }: Ready,
  caches: PageCaches,
  page: Page,
  nav: Navigation,
  notices: Notices,
) {
  const { server } = catalog;
  const cache = caches.of(server.machineIdentifier);
  const remember = (item: MediaItem, { machineIdentifier }: VerifiedServer = server) =>
    caches.of(machineIdentifier).seen.set(item.ratingKey, item);
  const inCatalog = () => [
    ...catalog.continueWatching,
    ...catalog.libraries.flatMap((library) => library.items),
  ];

  /** An item that this tab has seen, in full if it was opened, without asking the server. */
  const known = (ratingKey: string) =>
    cache.details.peek(ratingKey) ??
    cache.seen.get(ratingKey) ??
    inCatalog().find((item) => item.ratingKey === ratingKey);

  /** An item for an address: from what this tab has seen, else from the server. */
  async function resolve(ratingKey: string) {
    if (known(ratingKey) === undefined) await cache.loaded();
    const seen = known(ratingKey);
    if (seen) return Result.succeed(seen);
    const read = () => cache.details.read(ratingKey, () => client.details(server, ratingKey));
    const item = await read();
    // One request that got lost is worth another. A server that is gone is not.
    return Result.isFailure(item) &&
      isUnanswered(item.failure) &&
      (await cache.reach.settled()) === "Answers"
      ? read()
      : item;
  }

  /** What an item opens as: a page of its own, or for a photo the photo. */
  function stageOf(item: MediaItem, list?: readonly MediaItem[]): Stage {
    if (item.type !== "photo") return { kind: "Details", item };
    const now = page.latestStage();
    const behind =
      now.kind === "Details" ? now.item : now.kind === "Photo" ? now.behind : undefined;
    return { kind: "Photo", photo: item, list, behind };
  }

  /** Opens an item, which `list` was shown with when it is not the album it is in. */
  function open(item: MediaItem, list?: readonly MediaItem[], mode: "push" | "replace" = "push") {
    remember(item);
    notices.settle("Open");
    nav.go(page.view, stageOf(item, list), mode);
  }

  /** Open an item known only by key, such as an episode's show. */
  async function openByKey(ratingKey: string, mode: "push" | "replace" = "push") {
    const turn = page.begin();
    if (known(ratingKey) === undefined) page.setStatus("Opening");
    const result = await resolve(ratingKey);
    if (turn.isOver()) return;
    page.setStatus(null);
    if (Result.isFailure(result))
      return notices.say("Open", Problem.of(result.failure, { before: "That page did not open." }));
    open(result.success, undefined, mode);
  }

  /** Leaves a photo for what is behind it, or for its album when it was opened by a link. */
  function closePhoto(photo: MediaItem) {
    const isLink = Route.depth(window.history.state) === 0;
    if (isLink && photo.parentRatingKey !== undefined)
      void openByKey(photo.parentRatingKey, "replace");
    else nav.back();
  }

  /**
   * A watchlist title opens as the server's own item: one this tab has seen, else a search of the
   * server by title matched on the Discover id. Titles the server does not have say so.
   */
  async function openWatchlisted(entry: WatchlistEntry) {
    const seen = Watchlist.match(entry, [...cache.seen.values(), ...inCatalog()]);
    if (seen) return open(seen);
    const turn = page.begin();
    page.setStatus(`Looking for ${entry.title} on ${server.name}`);
    const asked = runResult(client.search(server, entry.title));
    cache.reach.follow(asked);
    const result = await asked;
    const isAway = Result.isFailure(result) && (await isGone(cache.reach, result.failure));
    if (turn.isOver()) return;
    page.setStatus(null);
    // The banner says why.
    if (isAway)
      return notices.say(
        "Open",
        Problem.say(
          `${entry.title} can be opened once ${server.name} is back. It is still on your watchlist.`,
        ),
      );
    if (Result.isFailure(result))
      return notices.say(
        "Open",
        Problem.of(result.failure, {
          before: `Could not look for ${entry.title} on ${server.name}.`,
          after: "It is still on your watchlist.",
        }),
      );
    const found = Watchlist.match(
      entry,
      result.success.groups.flatMap((group) => group.items),
    );
    if (found) return open(found);
    notices.say(
      "Open",
      Problem.say(
        `${entry.title} is on your Plex watchlist, but ${server.name} does not have it. Add it to a library in Plex to watch it here.`,
      ),
    );
  }

  return {
    reach: cache.reach,
    remember,
    known,
    resolve,
    stageOf,
    open,
    openByKey,
    openWatchlisted,
    closePhoto,
  };
}

export type ItemPages = ReturnType<typeof itemPages>;
