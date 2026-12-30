/** The account's Plex Watchlist, as the viewer last left it. */
import { Result } from "effect";
import { useEffect, useState } from "react";
import type { MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import { Watchlist } from "../client/watchlist";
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
  const [state, setState] = useState<WatchlistState>(() =>
    catalog.watchlist === undefined
      ? { kind: "Unknown" }
      : { kind: "Known", entries: catalog.watchlist },
  );
  useEffect(() => {
    if (catalog.watchlist !== undefined) {
      setState({ kind: "Known", entries: catalog.watchlist });
      return;
    }
    // Plex's own list was left out of the catalog, so read it by itself.
    let cancelled = false;
    void runResult(client.watchlist(session)).then((result) => {
      if (!cancelled && Result.isSuccess(result))
        setState({ kind: "Known", entries: result.success });
    });
    return () => {
      cancelled = true;
    };
  }, [client, session.token, catalog.watchlist]);

  /**
   * Add or remove an item. The shelf and toggle change at once; a refused change puts back only
   * this title, and says so, while the same account is signed in (Watchlist is account-wide across
   * servers).
   */
  async function set(item: MediaItem, on: boolean) {
    const key = Watchlist.keyOf(item);
    if (key === undefined || state.kind !== "Known") return false;
    const { token } = session;
    const before = state.entries;
    account.edits.watchlist += 1;
    setState({ kind: "Known", entries: Watchlist.toggled(before, item, key, on) });
    const result = await runResult(
      on ? client.addToWatchlist(session, key) : client.removeFromWatchlist(session, key),
    );
    if (Result.isSuccess(result)) {
      notices.tell("Watchlist", on ? "Added to your watchlist" : "Removed from your watchlist");
      return true;
    }
    if (account.current()?.session.token !== token) return false;
    setState((now) =>
      now.kind === "Known"
        ? { kind: "Known", entries: Watchlist.reverted(now.entries, before, key) }
        : now,
    );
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
