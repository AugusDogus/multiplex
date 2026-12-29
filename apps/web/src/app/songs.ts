/** What songs say of themselves wherever they are listed. */
import type { MediaItem } from "../client/library";

const musicTypes = new Set(["artist", "album", "track"]);

export const isMusic = (item: MediaItem) => musicTypes.has(item.type);

/** Who a song is by, and the album it is on. An album only has the first. */
export const songLine = (song: MediaItem) =>
  [song.originalTitle ?? song.grandparentTitle, song.parentTitle]
    .filter((part) => part !== undefined && part !== "")
    .join(" · ");

/** A song shows the cover of its album. */
export const songThumb = (song: MediaItem) =>
  song.thumb ?? song.parentThumb ?? song.grandparentThumb ?? song.art;
