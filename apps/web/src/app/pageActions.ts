import { type RefObject, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import { isAwaited } from "../client/access";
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
type PageActions = Pick<HomeProps, "onOpenHub"> & {
  readonly onOpenRoom: (roomId: string) => void;
  /** Resolves to whether this account is out of the room. */
  readonly onRemoveRoom: (roomId: string) => Promise<boolean>;
};

type Latest = {
  readonly page: PageActions;
  readonly cards: (server: VerifiedServer) => CardActions;
  /** Whether it is Home's, whose pages open without waiting for its token. */
  readonly isHome: (server: VerifiedServer) => boolean;
  /** A server that was there last time, once plex.tv has named it, or nothing when it does not. */
  readonly connected: (server: VerifiedServer) => Promise<VerifiedServer | undefined>;
};

const PageActions = {
  /**
   * The same functions for as long as the app is open, each calling the one last put in `latest`.
   * App makes new ones on every render; handing those out would redraw every card each time.
   */
  through: (latest: RefObject<Latest>): PageActions => ({
    onOpenHub: (hub) => latest.current.page.onOpenHub(hub),
    onOpenRoom: (roomId) => latest.current.page.onOpenRoom(roomId),
    onRemoveRoom: (roomId) => latest.current.page.onRemoveRoom(roomId),
  }),

  cards: (latest: RefObject<Latest>, server: VerifiedServer): CardActions => {
    async function act(run: (cards: CardActions) => void) {
      if (!isAwaited(server) || latest.current.isHome(server))
        return run(latest.current.cards(server));
      const named = await latest.current.connected(server);
      if (named !== undefined) run(latest.current.cards(named));
    }
    return {
      onSelect: (item) => void act((cards) => cards.onSelect(item)),
      onPlay: (item) => void act((cards) => cards.onPlay(item)),
      onRestart: (item) => void act((cards) => cards.onRestart(item)),
      onWatchTogether: (item) => void act((cards) => cards.onWatchTogether(item)),
      onRemoveFromContinueWatching: (item) =>
        void act((cards) => cards.onRemoveFromContinueWatching(item)),
      onSetWatched: (item, watched) => void act((cards) => cards.onSetWatched(item, watched)),
      onToggleWatchlist: (item, on) => void act((cards) => cards.onToggleWatchlist(item, on)),
      onAddToPlaylist: (item) => void act((cards) => cards.onAddToPlaylist(item)),
      onGetInfo: (item) => void act((cards) => cards.onGetInfo(item)),
      onQueue: (item, end) => void act((cards) => cards.onQueue(item, end)),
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
