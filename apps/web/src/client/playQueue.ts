import { Library, type MediaItem } from "./library";

/** The songs to play in order, and which of them plays. */
export type PlayQueue = {
  readonly items: readonly MediaItem[];
  readonly index: number;
};

export type QueueEnd = "Next" | "Last";

const isSong = (item: MediaItem) => item.type === "track";

const withItems = (queue: PlayQueue, change: (items: MediaItem[]) => void): PlayQueue => {
  const items = [...queue.items];
  change(items);
  return { ...queue, items };
};

export const PlayQueue = {
  /** What can join a queue: a song, or an album with all of its songs. */
  accepts: (item: MediaItem) => isSong(item) || item.type === "album",

  /** `item` and what follows it in `list`. A playlist can hold a song twice, so `item` is one of its own. */
  from: (item: MediaItem, list: readonly MediaItem[] = [item]): PlayQueue => {
    const items = list.filter(isSong);
    const index = items.indexOf(item);
    return index === -1 ? { items: [item], index: 0 } : { items, index };
  },

  /**
   * Puts the only song of a queue among the rest of its album. What was queued behind it in the
   * meantime still comes first.
   */
  within: (queue: PlayQueue, album: readonly MediaItem[]): PlayQueue => {
    const songs = album.filter(isSong);
    const [song, ...queued] = queue.items;
    const at = songs.findIndex((other) => other.ratingKey === song?.ratingKey);
    if (song === undefined || at === -1 || queue.index !== 0) return queue;
    return {
      items: [...songs.slice(0, at), song, ...queued, ...songs.slice(at + 1)],
      index: at,
    };
  },

  current: (queue: PlayQueue): MediaItem | undefined => queue.items[queue.index],

  upNext: (queue: PlayQueue): readonly MediaItem[] => queue.items.slice(queue.index + 1),

  /** Moves `by` songs on, or back when negative. `undefined` when there is none there. */
  move: (queue: PlayQueue, by: number): PlayQueue | undefined => {
    const index = queue.index + by;
    return queue.items[index] === undefined ? undefined : { ...queue, index };
  },

  add: (queue: PlayQueue, added: readonly MediaItem[], end: QueueEnd): PlayQueue =>
    withItems(queue, (items) =>
      items.splice(end === "Next" ? queue.index + 1 : items.length, 0, ...added.filter(isSong)),
    ),

  /** Takes the song `place` places into `upNext` out. */
  remove: (queue: PlayQueue, place: number): PlayQueue =>
    withItems(queue, (items) => items.splice(queue.index + 1 + place, 1)),

  /** The song Play starts in an album: the chapter a spoken book is at, else the first. */
  firstOf: (album: readonly MediaItem[]): MediaItem | undefined => {
    const songs = album.filter(isSong);
    return songs.find((song) => Library.resumeMs(song) > 0) ?? songs[0];
  },
} as const;
