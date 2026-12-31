/** What can be done with a title besides opening it, from its card or its row in a list. */
import {
  Bookmark,
  BookmarkCheck,
  Check,
  EyeOff,
  FileText,
  Info,
  ListEnd,
  ListPlus,
  ListStart,
  Play,
  Trash2,
  Users,
} from "lucide-react";
import type { QueueEnd } from "~/client/playQueue";
import { MenuItem, MenuSeparator } from "~/components/ui/menu";

/** Only what is here is offered. */
export interface TitleActions {
  readonly onPlay?: (() => void) | undefined;
  readonly onWatchTogether?: (() => void) | undefined;
  readonly onMarkWatched?: (() => void) | undefined;
  readonly onMarkUnwatched?: (() => void) | undefined;
  readonly onToggleWatchlist?: (() => void) | undefined;
  readonly onWatchlist?: boolean | undefined;
  readonly onAddToPlaylist?: (() => void) | undefined;
  readonly onGetInfo?: (() => void) | undefined;
  /** Adds it to the music that plays. */
  readonly onQueue?: ((end: QueueEnd) => void) | undefined;
  readonly onRemoveFromContinueWatching?: (() => void) | undefined;
}

/** The entries of its menu. */
export function TitleMenuItems({
  onOpen,
  onPlay,
  onWatchTogether,
  onMarkWatched,
  onMarkUnwatched,
  onToggleWatchlist,
  onWatchlist,
  onAddToPlaylist,
  onGetInfo,
  onQueue,
  onRemoveFromContinueWatching,
}: TitleActions & { readonly onOpen: () => void }) {
  return (
    <>
      {onPlay ? (
        <MenuItem onClick={onPlay}>
          <Play />
          Play
        </MenuItem>
      ) : null}
      {onWatchTogether ? (
        <MenuItem onClick={onWatchTogether}>
          <Users />
          Watch Together
        </MenuItem>
      ) : null}
      {onQueue ? (
        <>
          <MenuItem onClick={() => onQueue("Next")}>
            <ListStart />
            Play Next
          </MenuItem>
          <MenuItem onClick={() => onQueue("Last")}>
            <ListEnd />
            Add to Queue
          </MenuItem>
        </>
      ) : null}
      {onMarkWatched ? (
        <MenuItem onClick={onMarkWatched}>
          <Check />
          Mark Watched
        </MenuItem>
      ) : null}
      {onMarkUnwatched ? (
        <MenuItem onClick={onMarkUnwatched}>
          <EyeOff />
          Mark Unwatched
        </MenuItem>
      ) : null}
      {onToggleWatchlist ? (
        <MenuItem onClick={onToggleWatchlist}>
          {onWatchlist ? <BookmarkCheck /> : <Bookmark />}
          {onWatchlist ? "Remove from Watchlist" : "Add to Watchlist"}
        </MenuItem>
      ) : null}
      {onAddToPlaylist ? (
        <MenuItem onClick={onAddToPlaylist}>
          <ListPlus />
          Add to Playlist
        </MenuItem>
      ) : null}
      <MenuSeparator />
      <MenuItem onClick={onOpen}>
        <Info />
        Details
      </MenuItem>
      {onGetInfo ? (
        <MenuItem onClick={onGetInfo}>
          <FileText />
          Get Info
        </MenuItem>
      ) : null}
      {onRemoveFromContinueWatching ? (
        <>
          <MenuSeparator />
          <MenuItem variant="destructive" onClick={onRemoveFromContinueWatching}>
            <Trash2 />
            Remove from Continue Watching
          </MenuItem>
        </>
      ) : null}
    </>
  );
}
