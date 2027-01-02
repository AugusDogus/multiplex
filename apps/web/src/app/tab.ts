/** Which entry of the phone's bar a page belongs to. */
import { useRef } from "react";
import type { View } from "./page";
import { Route } from "./router";

export type Tab = "Home" | "Library" | "Search" | "You";

/** The one a page is in wherever it was opened from. The watchlist has its mark at the top. */
function ownTab(view: View): Tab | "None" | undefined {
  switch (view.kind) {
    case "Home":
    case "Rooms":
      return "Home";
    case "Library":
    case "Section":
      return "Library";
    case "Search":
      return "Search";
    case "Settings":
    case "Server":
      return "You";
    case "Watchlist":
      return "None";
    default:
      return undefined;
  }
}

/** For a list or a person that only an address has named. */
const withoutOrigin = (view: View): Tab =>
  view.kind === "Collection" || view.kind === "Playlist" ? "Library" : "Home";

/**
 * The entry that `view` belongs to. A list or a person stays in the one that it was opened from,
 * also when Back or Forward return to it.
 */
export function useTab(view: View): Tab | undefined {
  const opened = useRef(new Map<string, Tab | "None">());
  const last = useRef<Tab | "None">(undefined);
  const address = Route.format(view);
  const tab = ownTab(view) ?? opened.current.get(address) ?? last.current ?? withoutOrigin(view);
  opened.current.set(address, tab);
  last.current = tab;
  return tab === "None" ? undefined : tab;
}
