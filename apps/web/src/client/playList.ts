import { Format } from "./format";
import { Library, type MediaItem } from "./library";

const isSong = (item: MediaItem) => item.type === "track";
const videoTypes = new Set(["movie", "episode", "clip"]);
/** Photos open instead, and shows and albums have pages of their own. */
const plays = (item: MediaItem) =>
  isSong(item) || (videoTypes.has(item.type) && Library.isPlayable(item));

const songsIn = (items: readonly MediaItem[]) => items.filter(isSong);

/** The titles of an album, a collection or a playlist, as something to play. */
export const PlayList = {
  /** What Play starts: the chapter a spoken book is at, else the first title that plays. */
  first: (items: readonly MediaItem[]): MediaItem | undefined =>
    items.find((item) => isSong(item) && Library.resumeMs(item) > 0) ?? items.find(plays),

  /** The songs, when there is more than one to mix. */
  songsToMix: (items: readonly MediaItem[]): readonly MediaItem[] => {
    const songs = songsIn(items);
    return songs.length > 1 ? songs : [];
  },

  /** The same songs in any order. */
  shuffled: (songs: readonly MediaItem[], random: () => number = Math.random) => {
    const left = [...songs];
    return songs.flatMap(() => left.splice(Math.floor(random() * left.length), 1));
  },

  /** `4 songs · 11m`, `1 album`, and `7 items` for a mix. Only what plays has a length of its own. */
  summary: (items: readonly MediaItem[]): string => {
    const all = (type: string) => items.length > 0 && items.every((item) => item.type === type);
    const count = (
      all("track") ? Format.songCount : all("album") ? Format.albumCount : Format.itemCount
    )(items.length);
    const length = items.every(plays)
      ? items.reduce((sum, item) => sum + (item.duration ?? 0), 0)
      : 0;
    return length > 0 ? `${count} · ${Format.duration(length)}` : count;
  },
} as const;
