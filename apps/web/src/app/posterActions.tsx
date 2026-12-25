import { createContext, type ReactNode, useContext } from "react";
import type { MediaItem } from "../client/library";

export interface PosterActionsContextValue {
  readonly isWatched: (item: MediaItem) => boolean;
  readonly hasWatchProgress: (item: MediaItem) => boolean;
  readonly onSetWatched: (item: MediaItem, watched: boolean) => void;
  readonly isOnWatchlist: (item: MediaItem) => boolean | undefined;
  readonly onToggleWatchlist: (item: MediaItem, on: boolean) => void;
  readonly onAddToPlaylist: (item: MediaItem) => void;
  readonly onGetInfo: (item: MediaItem) => void;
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
