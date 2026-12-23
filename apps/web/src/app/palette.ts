import type { MediaItem, SearchGroup } from "../client/library";
import type { VerifiedServer } from "../client/discovery";

/** A command the palette can run without a search: navigation and app-level actions. */
export type PaletteAction = {
  readonly id: string;
  readonly label: string;
  readonly icon: "home" | "watchlist" | "settings" | "light" | "dark" | "system";
  /** Extra words the action answers to, e.g. "logout" for Settings. */
  readonly keywords?: readonly string[];
  /** The choice already in effect, such as the theme in use. */
  readonly current?: boolean;
  readonly run: () => void;
};

/** A search result and the server it is on. */
export type Found = { readonly server: VerifiedServer; readonly item: MediaItem };
export type FoundGroup = { readonly label: string; readonly found: readonly Found[] };

export type PaletteRow =
  | { readonly kind: "Action"; readonly id: string; readonly action: PaletteAction }
  | { readonly kind: "Item"; readonly id: string; readonly found: Found };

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

  /** Every server's groups as one list: same-named groups join, in the first server's order. */
  merge: (
    answers: readonly {
      readonly server: VerifiedServer;
      readonly groups: readonly SearchGroup[];
    }[],
  ): readonly FoundGroup[] => {
    const merged = new Map<string, readonly Found[]>();
    for (const { server, groups } of answers)
      for (const { label, items } of groups)
        merged.set(label, [
          ...(merged.get(label) ?? []),
          ...items.map((item): Found => ({ server, item })),
        ]);
    return Array.from(merged, ([label, found]) => ({ label, found }));
  },

  /** Rows in display order: matching actions, then results. Row ids are stable. */
  sections: (
    actions: readonly PaletteAction[],
    query: string,
    results: readonly FoundGroup[],
  ): readonly PaletteSection[] => {
    const matching = actions
      .filter((action) => Palette.matches(action, query))
      .map((action): PaletteRow => ({ kind: "Action", id: `action-${action.id}`, action }));
    return [
      ...(matching.length > 0 ? [{ title: "Actions", rows: matching }] : []),
      ...results.map((group): PaletteSection => ({
        title: group.label,
        rows: group.found.map((found): PaletteRow => ({
          kind: "Item",
          id: `item-${found.server.machineIdentifier}-${found.item.ratingKey}`,
          found,
        })),
      })),
    ];
  },

  /** Arrow-key movement through `count` rows, wrapping at both ends. */
  move: (active: number, delta: 1 | -1, count: number) =>
    count === 0 ? 0 : (((active + delta) % count) + count) % count,
} as const;
