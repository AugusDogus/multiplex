import type { MediaItem, SearchGroup } from "../client/library";
import type { PlayerIconName } from "../components/ui/PlayerIcon";

/** A command the palette can run without a search: navigation and app-level actions. */
export type PaletteAction = {
  readonly id: string;
  readonly label: string;
  readonly group: "Go to" | "Actions";
  readonly icon: PlayerIconName;
  /** Extra words the action answers to, e.g. "logout" for Settings. */
  readonly keywords?: readonly string[];
  /** Key hint shown at the row's end, one key per entry. */
  readonly keys?: readonly string[];
  readonly run: () => void;
};

export type PaletteRow =
  | { readonly kind: "Action"; readonly id: string; readonly action: PaletteAction }
  | { readonly kind: "Item"; readonly id: string; readonly item: MediaItem };

export type PaletteSection = { readonly title: string; readonly rows: readonly PaletteRow[] };

const words = (text: string) =>
  text
    .toLowerCase()
    .split(/[^\p{L}\p{N}]+/u)
    .filter((w) => w !== "");

export const Palette = {
  /** Every query word starts some word of the label or keywords: "go mov" finds "Go to Movies". */
  matches: (action: PaletteAction, query: string) => {
    const wanted = words(query);
    if (wanted.length === 0) return true;
    const have = [...words(action.label), ...(action.keywords ?? []).flatMap(words)];
    return wanted.every((w) => have.some((h) => h.startsWith(w)));
  },

  /**
   * Rows in display order: matching actions grouped first (Go to, then Actions), then search
   * results in the server's grouping. Row ids are stable for `aria-activedescendant`.
   */
  sections: (
    actions: readonly PaletteAction[],
    query: string,
    results: readonly SearchGroup[],
  ): readonly PaletteSection[] => {
    const matching = actions.filter((a) => Palette.matches(a, query));
    const groups = (["Go to", "Actions"] as const).flatMap((title): PaletteSection[] => {
      const rows = matching
        .filter((a) => a.group === title)
        .map((action): PaletteRow => ({ kind: "Action", id: `action-${action.id}`, action }));
      return rows.length > 0 ? [{ title, rows }] : [];
    });
    const found = results.map((group): PaletteSection => ({
      title: group.label,
      rows: group.items.map((item): PaletteRow => ({
        kind: "Item",
        id: `item-${group.kind}-${item.ratingKey}`,
        item,
      })),
    }));
    return [...groups, ...found];
  },

  /** Arrow-key movement through `count` rows, wrapping at both ends. */
  move: (active: number, delta: 1 | -1, count: number) =>
    count === 0 ? 0 : (((active + delta) % count) + count) % count,
} as const;
