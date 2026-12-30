/** Bringing copies of a title in line with what is known to have been watched since. */
import { Library, type MediaItem } from "./library";

/** What a server counts for the viewer; all else about a title is the same for everybody. */
type Progress = Pick<MediaItem, "viewOffset" | "viewCount" | "viewedLeafCount">;

const progressOf = ({ viewOffset, viewCount, viewedLeafCount }: MediaItem): Progress => ({
  ...(viewOffset === undefined ? {} : { viewOffset }),
  ...(viewCount === undefined ? {} : { viewCount }),
  ...(viewedLeafCount === undefined ? {} : { viewedLeafCount }),
});

/** `item` itself when that is its progress already, so that nothing is drawn again for it. */
function withProgress(item: MediaItem, progress: Progress): MediaItem {
  if (
    item.viewOffset === progress.viewOffset &&
    item.viewCount === progress.viewCount &&
    item.viewedLeafCount === progress.viewedLeafCount
  )
    return item;
  const { viewOffset: _offset, viewCount: _count, viewedLeafCount: _leaves, ...rest } = item;
  return { ...rest, ...progress };
}

function wholly(item: MediaItem, watched: boolean): MediaItem {
  if (!Library.tracksProgress(item))
    return withProgress(item, watched ? { viewedLeafCount: item.leafCount ?? 0 } : {});
  return withProgress(item, watched ? { viewCount: Math.max(1, item.viewCount ?? 0) } : {});
}

/** How many episodes or songs a mark adds to the watched ones of whatever holds the title. */
function change(marked: MediaItem, watched: boolean): number {
  if (Library.tracksProgress(marked))
    return watched === (marked.viewCount ?? 0) > 0 ? 0 : watched ? 1 : -1;
  const seen = marked.viewedLeafCount ?? 0;
  return watched ? (marked.leafCount ?? seen) - seen : -seen;
}

export const ProgressMarks = {
  /** Whether `item` is `whole`, or a season, episode or song of it. */
  isWithin: (item: MediaItem, whole: MediaItem) =>
    [item.ratingKey, item.parentRatingKey, item.grandparentRatingKey].includes(whole.ratingKey),

  /** `item` after `marked`, as it was before, has been marked watched or unwatched. */
  marked: (item: MediaItem, marked: MediaItem, watched: boolean): MediaItem => {
    if (ProgressMarks.isWithin(item, marked)) return wholly(item, watched);
    const holdsIt = [marked.parentRatingKey, marked.grandparentRatingKey].includes(item.ratingKey);
    if (!holdsIt || item.leafCount === undefined) return item;
    const viewedLeafCount = (item.viewedLeafCount ?? 0) + change(marked, watched);
    return withProgress(item, {
      ...progressOf(item),
      viewedLeafCount: Math.min(item.leafCount, Math.max(0, viewedLeafCount)),
    });
  },

  /** `item` with the progress that `latest`, a newer copy of the same title, came with. */
  learned: (item: MediaItem, latest: MediaItem): MediaItem =>
    withProgress(item, progressOf(latest)),
} as const;
