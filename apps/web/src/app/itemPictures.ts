/** Which pictures of a title are drawn, and how large. What is loaded ahead has to be the same. */
import type { MediaItem } from "../client/library";
import { isMusic, songThumb } from "./songs";

type Asked = {
  readonly path: string | undefined;
  readonly width: number;
  readonly height: number;
};

/** On a card, of any shape. */
export const posterSize = { width: 320, height: 480 } as const;

export function itemPosterThumb(item: MediaItem): string | undefined {
  if (item.type === "episode")
    return (
      item.grandparentThumb ?? item.parentThumb ?? item.thumb ?? item.grandparentArt ?? item.art
    );
  return item.thumb ?? item.art;
}

/** In a row of a list: a still for what was filmed that way, else the poster or the cover. */
export const rowPicture = (
  item: MediaItem,
): { readonly path: string | undefined; readonly shape: "still" | "poster" | "square" } => {
  if (item.type === "episode" || item.type === "clip")
    return { path: item.thumb ?? itemPosterThumb(item), shape: "still" };
  if (isMusic(item)) return { path: songThumb(item), shape: "square" };
  return {
    path: itemPosterThumb(item),
    shape: item.type === "photo" || item.type === "photoalbum" ? "square" : "poster",
  };
};

/** At the top of its own page. */
export const heroPictures = (
  item: MediaItem,
): { readonly poster: Asked; readonly backdrop: Asked } => ({
  poster: {
    path: item.type === "track" ? songThumb(item) : itemPosterThumb(item),
    width: 440,
    height: isMusic(item) ? 440 : 660,
  },
  backdrop: { path: item.art ?? item.grandparentArt, width: 1920, height: 1080 },
});
