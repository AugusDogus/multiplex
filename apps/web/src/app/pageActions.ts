import { type RefObject, useRef, useState } from "react";
import type { HomeProps } from "./Home";
import type { PosterActionsContextValue } from "./posterActions";

/** What Home and its cards can do. */
export type PageActions = Pick<
  HomeProps,
  | "onSelect"
  | "onSelectWatchlist"
  | "onPlay"
  | "onRestart"
  | "onWatchTogether"
  | "onOpenHub"
  | "onOpenWatchlist"
> &
  Pick<
    PosterActionsContextValue,
    "onSetWatched" | "onToggleWatchlist" | "onAddToPlaylist" | "onGetInfo" | "onQueue"
  > & {
    readonly onOpenRoom: (roomId: string) => void;
    /** Resolves to whether this account is out of the room. */
    readonly onRemoveRoom: (roomId: string) => Promise<boolean>;
    readonly onRemoveFromContinueWatching: HomeProps["onSelect"];
  };

const PageActions = {
  /**
   * The same functions for as long as the app is open, each calling the one last put in `latest`.
   * App makes new ones on every render; handing those out would redraw every card each time.
   */
  through: (latest: RefObject<PageActions | null>): PageActions => ({
    onSelect: (item) => latest.current?.onSelect(item),
    onSelectWatchlist: (entry) => latest.current?.onSelectWatchlist(entry),
    onPlay: (item) => latest.current?.onPlay(item),
    onRestart: (item) => latest.current?.onRestart(item),
    onWatchTogether: (item) => latest.current?.onWatchTogether(item),
    onOpenHub: (hub) => latest.current?.onOpenHub(hub),
    onOpenWatchlist: () => latest.current?.onOpenWatchlist(),
    onOpenRoom: (roomId) => latest.current?.onOpenRoom(roomId),
    onRemoveRoom: async (roomId) => (await latest.current?.onRemoveRoom(roomId)) ?? false,
    onRemoveFromContinueWatching: (item) => latest.current?.onRemoveFromContinueWatching(item),
    onSetWatched: (item, watched) => latest.current?.onSetWatched(item, watched),
    onToggleWatchlist: (item, on) => latest.current?.onToggleWatchlist(item, on),
    onAddToPlaylist: (item) => latest.current?.onAddToPlaylist(item),
    onGetInfo: (item) => latest.current?.onGetInfo(item),
    onQueue: (item, end) => latest.current?.onQueue(item, end),
  }),
} as const;

/** `actions` as of the latest render, behind functions that stay the same. */
export function usePageActions(actions: PageActions): PageActions {
  const latest = useRef<PageActions | null>(null);
  latest.current = actions;
  const [stable] = useState(() => PageActions.through(latest));
  return stable;
}
