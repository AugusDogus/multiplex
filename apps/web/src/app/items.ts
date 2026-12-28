/** Opening the page of a film, show or anything else a server has. */
import { Result } from "effect";
import type { MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import { Watchlist, type WatchlistEntry } from "../client/watchlist";
import type { Ready } from "./catalogCache";
import type { Navigation } from "./navigation";
import type { Page } from "./page";
import { runResult } from "./run";
import type { Notices } from "./useNotice";

export function itemPages(
  { client, catalog }: Ready,
  page: Page,
  nav: Navigation,
  notices: Notices,
) {
  const { server } = catalog;
  const remember = (item: MediaItem) => page.seen.set(item.ratingKey, item);
  const inCatalog = () => [
    ...catalog.continueWatching,
    ...catalog.libraries.flatMap((library) => library.items),
  ];

  /** An item for an address: from what this tab has seen, else from the server. */
  async function resolve(ratingKey: string) {
    const seen =
      page.seen.get(ratingKey) ?? inCatalog().find((item) => item.ratingKey === ratingKey);
    if (seen) return Result.succeed(seen);
    page.setStatus("Opening");
    const result = await runResult(client.details(server, ratingKey));
    if (Result.isSuccess(result)) remember(result.success);
    return result;
  }

  function open(item: MediaItem) {
    remember(item);
    notices.settle("Open");
    nav.go(page.view, { kind: "Details", item });
  }

  /** Open an item known only by key, such as an episode's show. */
  async function openByKey(ratingKey: string) {
    const turn = page.begin();
    const result = await resolve(ratingKey);
    if (turn.isOver()) return;
    page.setStatus(null);
    if (Result.isFailure(result))
      return notices.say("Open", Problem.of(result.failure, { before: "That page did not open." }));
    open(result.success);
  }

  /**
   * A watchlist title opens as the server's own item: one this tab has seen, else a search of the
   * server by title matched on the Discover id. Titles the server does not have say so.
   */
  async function openWatchlisted(entry: WatchlistEntry) {
    const seen = Watchlist.match(entry, [...page.seen.values(), ...inCatalog()]);
    if (seen) return open(seen);
    const turn = page.begin();
    page.setStatus(`Looking for ${entry.title} on ${server.name}`);
    const result = await runResult(client.search(server, entry.title));
    if (turn.isOver()) return;
    page.setStatus(null);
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
      result.success.flatMap((group) => group.items),
    );
    if (found) return open(found);
    notices.say(
      "Open",
      Problem.say(
        `${entry.title} is on your Plex watchlist, but ${server.name} does not have it. Add it to a library in Plex to watch it here.`,
      ),
    );
  }

  return { remember, resolve, open, openByKey, openWatchlisted };
}

export type ItemPages = ReturnType<typeof itemPages>;
