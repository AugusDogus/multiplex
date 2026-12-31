/** What stands under the name of a title on its card. */
import { Library, type MediaItem } from "../client/library";
import { songLine } from "./songs";

export function itemSubtitle(item: MediaItem): string | undefined {
  if (item.type === "episode") {
    const lines = [item.title, Library.episodeCode(item)].filter(Boolean);
    return lines.length > 0 ? lines.join("\n") : undefined;
  }
  if (item.year !== undefined) return String(item.year);
  return item.type === "show" ? "TV Show" : undefined;
}

/** What stands beside its own name in a list: its year, or its show and place in that. */
export function itemLine(item: MediaItem): string {
  if (item.type === "track") return songLine(item);
  const show = item.type === "season" ? item.parentTitle : item.grandparentTitle;
  return [
    show,
    Library.episodeCode(item),
    show === undefined && item.year !== undefined ? String(item.year) : undefined,
  ]
    .filter((part) => part !== undefined && part !== "")
    .join(" · ");
}

export const linesUnder = (item: MediaItem) => itemSubtitle(item)?.split("\n").length ?? 0;
