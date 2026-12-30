import { type RefObject, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import type { HomeProps } from "./Home";
import type { PosterActionsContextValue } from "./posterActions";

type OnItem = (item: MediaItem) => void;

/** What the cards of one server can do, on that server. */
export type CardActions = Pick<
  PosterActionsContextValue,
  "onSetWatched" | "onToggleWatchlist" | "onAddToPlaylist" | "onGetInfo" | "onQueue"
> & {
  readonly onSelect: OnItem;
  readonly onPlay: OnItem;
  /** Plays from the start, whatever was watched. */
  readonly onRestart: OnItem;
  readonly onWatchTogether: OnItem;
  readonly onRemoveFromContinueWatching: OnItem;
};

/** What Home can do besides. */
type PageActions = Pick<HomeProps, "onSelectWatchlist" | "onOpenHub" | "onOpenWatchlist"> & {
  readonly onOpenRoom: (roomId: string) => void;
  /** Resolves to whether this account is out of the room. */
  readonly onRemoveRoom: (roomId: string) => Promise<boolean>;
};

type Latest = {
  readonly page: PageActions;
  readonly cards: (server: VerifiedServer) => CardActions;
};

const PageActions = {
  /**
   * The same functions for as long as the app is open, each calling the one last put in `latest`.
   * App makes new ones on every render; handing those out would redraw every card each time.
   */
  through: (latest: RefObject<Latest>): PageActions => ({
    onSelectWatchlist: (entry) => latest.current.page.onSelectWatchlist(entry),
    onOpenHub: (hub) => latest.current.page.onOpenHub(hub),
    onOpenWatchlist: () => latest.current.page.onOpenWatchlist(),
    onOpenRoom: (roomId) => latest.current.page.onOpenRoom(roomId),
    onRemoveRoom: (roomId) => latest.current.page.onRemoveRoom(roomId),
  }),

  cards: (latest: RefObject<Latest>, server: VerifiedServer): CardActions => {
    const now = () => latest.current.cards(server);
    return {
      onSelect: (item) => now().onSelect(item),
      onPlay: (item) => now().onPlay(item),
      onRestart: (item) => now().onRestart(item),
      onWatchTogether: (item) => now().onWatchTogether(item),
      onRemoveFromContinueWatching: (item) => now().onRemoveFromContinueWatching(item),
      onSetWatched: (item, watched) => now().onSetWatched(item, watched),
      onToggleWatchlist: (item, on) => now().onToggleWatchlist(item, on),
      onAddToPlaylist: (item) => now().onAddToPlaylist(item),
      onGetInfo: (item) => now().onGetInfo(item),
      onQueue: (item, end) => now().onQueue(item, end),
    };
  },
} as const;

/** The actions as of the latest render, behind functions that stay the same. */
export function usePageActions(actions: Latest) {
  const latest = useRef(actions);
  latest.current = actions;
  const [stable] = useState(() => {
    const made = new WeakMap<VerifiedServer, CardActions>();
    return {
      page: PageActions.through(latest),
      /** What the cards of `server` can do, whichever server the page is on. */
      cardsOf: (server: VerifiedServer): CardActions => {
        const known = made.get(server) ?? PageActions.cards(latest, server);
        made.set(server, known);
        return known;
      },
    };
  });
  return stable;
}
