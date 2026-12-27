import { type MediaItem, type SearchGroup, searchGroups } from "../client/library";
import type { VerifiedServer } from "../client/discovery";
import type { Route } from "./router";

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

  /** Every server's groups as one list: groups of a kind join, whichever servers had them. */
  merge: (
    answers: readonly {
      readonly server: VerifiedServer;
      readonly groups: readonly SearchGroup[];
    }[],
  ): readonly FoundGroup[] =>
    searchGroups.flatMap(({ kind, label }) => {
      const found = answers.flatMap(({ server, groups }) =>
        groups
          .filter((group) => group.kind === kind)
          .flatMap((group) => group.items.map((item): Found => ({ server, item }))),
      );
      return found.length > 0 ? [{ label, found }] : [];
    }),

  /** The page a collection opens; every other result opens as an item's details. */
  collectionPage: (item: MediaItem): Extract<Route, { readonly kind: "Collection" }> | undefined =>
    item.type === "collection"
      ? { kind: "Collection", ratingKey: item.ratingKey, title: item.title }
      : undefined,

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
