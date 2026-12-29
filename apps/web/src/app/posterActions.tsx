import { createContext, type ReactNode, useContext } from "react";
import type { MediaItem } from "../client/library";
import type { QueueEnd } from "../client/playQueue";

export interface PosterActionsContextValue {
  readonly isWatched: (item: MediaItem) => boolean;
  readonly hasWatchProgress: (item: MediaItem) => boolean;
  readonly onSetWatched: (item: MediaItem, watched: boolean) => void;
  readonly isOnWatchlist: (item: MediaItem) => boolean | undefined;
  readonly onToggleWatchlist: (item: MediaItem, on: boolean) => void;
  readonly onAddToPlaylist: (item: MediaItem) => void;
  readonly onGetInfo: (item: MediaItem) => void;
  /** Whether an item can join the music that plays. */
  readonly canQueue: (item: MediaItem) => boolean;
  readonly onQueue: (item: MediaItem, end: QueueEnd) => void;
  /** Bumped when watch progress may have changed, so lists that hold their own items reread them. */
  readonly revision: number;
}

const PosterActionsContext = createContext<PosterActionsContextValue | null>(null);

export function PosterActionsProvider({
  value,
  children,
}: {
  readonly value: PosterActionsContextValue;
  readonly children: ReactNode;
}) {
  return <PosterActionsContext.Provider value={value}>{children}</PosterActionsContext.Provider>;
}

export function usePosterActions(): PosterActionsContextValue | null {
  return useContext(PosterActionsContext);
}

export const useProgressRevision = (): number => usePosterActions()?.revision ?? 0;

/** The song that plays, for the lists it is in. */
const PlayingSongContext = createContext<(item: MediaItem) => boolean>(() => false);

export const PlayingSongProvider = PlayingSongContext.Provider;

export const useIsPlaying = () => useContext(PlayingSongContext);
