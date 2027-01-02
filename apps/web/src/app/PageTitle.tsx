import { useEffect } from "react";
import { Facts } from "../client/facts";
import type { MediaItem } from "../client/library";
import { type Route, settingsPages } from "./router";

const site = "Multiplex";

/** What a page is called, in its tab, in the history and to a screen reader. */
export const PageName = {
  search: "Search",
  item: (item: MediaItem) => Facts.name(item),
  playing: (title: string) => `Playing ${title}`,
  room: (item: MediaItem) => `Watch Together: ${Facts.name(item)}`,

  /** A page under any item, player or room. `library` is the one that a library page shows. */
  of: (
    view: Exclude<Route, { readonly kind: "Item" | "Watch" | "Room" }>,
    library: string | undefined,
  ): string => {
    switch (view.kind) {
      case "Home":
        return "Home";
      case "Watchlist":
        return "Watchlist";
      case "Library":
      case "Section":
        return library ?? "Library";
      case "Hub":
      case "Collection":
      case "Playlist":
        return view.title;
      case "Person":
        return view.name;
      case "Rooms":
        return "Watch Together";
      case "Search":
        return PageName.search;
      case "Server":
        return "Server";
      case "Settings":
        return `${settingsPages.find(({ page }) => page === view.page)?.title} settings`;
    }
  },
} as const;

/** Names the browser tab after the page while it is on screen, or after the app until it has a name. */
export function PageTitle(props: { readonly name: string | undefined }) {
  const { name } = props;
  useEffect(() => {
    document.title = name === undefined ? site : `${name} | ${site}`;
    return () => {
      document.title = site;
    };
  }, [name]);
  return null;
}

/** The main heading of a page whose design shows none. */
export const HiddenHeading = (props: { readonly children: string }) => (
  <h1 className="sr-only">{props.children}</h1>
);
