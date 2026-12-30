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
