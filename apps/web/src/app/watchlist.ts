/** The account's Plex Watchlist, as the viewer last left it. */
import { Result } from "effect";
import { useMemo } from "react";
import type { MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import { Watchlist, type WatchlistEntry } from "../client/watchlist";
import type { Account } from "./account";
import type { Ready } from "./catalogCache";
import type { WatchlistState } from "./Home";
import { runResult } from "./run";
import type { Notices } from "./useNotice";

export function useWatchlist(
  { client, session, catalog }: Ready,
  account: Account,
  notices: Notices,
) {
  const { watchlist } = catalog;
  const state = useMemo(
    (): WatchlistState =>
      watchlist === undefined ? { kind: "Unknown" } : { kind: "Known", entries: watchlist },
    [watchlist],
  );
  /** It is account-wide, so it is the same whichever server is on screen. */
  const change = (update: (entries: readonly WatchlistEntry[]) => readonly WatchlistEntry[]) =>
    account.changeAccount(session.token, (now) =>
      now.watchlist === undefined ? now : { ...now, watchlist: update(now.watchlist) },
    );

  /**
   * Add or remove an item. The shelf and toggle change at once; a refused change puts back only
   * this title, and says so, while the same account is signed in.
   */
  async function set(item: MediaItem, on: boolean) {
    const key = Watchlist.keyOf(item);
    if (key === undefined || state.kind !== "Known") return false;
    const { token } = session;
    const before = state.entries;
    account.edits.watchlist += 1;
    change((entries) => Watchlist.toggled(entries, item, key, on));
    const result = await runResult(
      on ? client.addToWatchlist(session, key) : client.removeFromWatchlist(session, key),
    );
    if (Result.isSuccess(result)) {
      notices.tell("Watchlist", on ? "Added to your watchlist" : "Removed from your watchlist");
      return true;
    }
    if (account.current()?.session.token !== token) return false;
    change((entries) => Watchlist.reverted(entries, before, key));
    notices.say(
      "Watchlist",
      Problem.of(result.failure, {
        before: `${item.title} was not ${on ? "added to" : "removed from"} your Plex watchlist.`,
      }),
    );
    return false;
  }

  return { state, set };
}
