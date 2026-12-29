import { Format } from "./format";
import { Library, type MediaItem } from "./library";

const isSong = (item: MediaItem) => item.type === "track";
const videoTypes = new Set(["movie", "episode", "clip"]);
/** Photos open instead, and shows and albums have pages of their own. */
const plays = (item: MediaItem) =>
  isSong(item) || (videoTypes.has(item.type) && Library.isPlayable(item));

const songsIn = (items: readonly MediaItem[]) => items.filter(isSong);

const lengthOf = (items: readonly MediaItem[]) =>
  Format.duration(items.reduce((sum, item) => sum + (item.duration ?? 0), 0));

/**
 * Whether every track is too long for a song. Plex does not tell a spoken book from music, so these may
 * as well be concerts or mixes, and calling them chapters could be wrong too.
 */
const areLongTracks = (items: readonly MediaItem[]) =>
  items.length > 0 && items.every((item) => isSong(item) && !Library.isShortSong(item));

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

  /** `4 songs`, `1 album`, and `7 items` for a mix. Long tracks only say how long they take: `31h 18m`. */
  size: (items: readonly MediaItem[]): string => {
    if (areLongTracks(items)) return lengthOf(items);
    const all = (type: string) => items.length > 0 && items.every((item) => item.type === type);
    return (all("track") ? Format.songCount : all("album") ? Format.albumCount : Format.itemCount)(
      items.length,
    );
  },

  /** The size with the length, `4 songs · 11m`. Only what plays has a length of its own. */
  summary: (items: readonly MediaItem[]): string => {
    const size = PlayList.size(items);
    const hasLength = items.every(plays) && items.some((item) => (item.duration ?? 0) > 0);
    return hasLength && !areLongTracks(items) ? `${size} · ${lengthOf(items)}` : size;
  },
} as const;
