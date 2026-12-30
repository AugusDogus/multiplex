/** What stands under the name of a title on its card. */
import { Library, type MediaItem } from "../client/library";

export function itemSubtitle(item: MediaItem): string | undefined {
  if (item.type === "episode") {
    const lines = [item.title, Library.episodeCode(item)].filter(Boolean);
    return lines.length > 0 ? lines.join("\n") : undefined;
  }
  if (item.year !== undefined) return String(item.year);
  return item.type === "show" ? "TV Show" : undefined;
}

export const linesUnder = (item: MediaItem) => itemSubtitle(item)?.split("\n").length ?? 0;
