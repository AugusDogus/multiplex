import type { VerifiedServer } from "../client/discovery";
import { type MediaItem, type SearchResults, searchGroups } from "../client/library";
import type { FoundPerson } from "../client/people";
import { Route } from "./router";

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
export type Found =
  | { readonly server: VerifiedServer; readonly item: MediaItem }
  | { readonly server: VerifiedServer; readonly person: FoundPerson };
export type FoundGroup = { readonly label: string; readonly found: readonly Found[] };

export type PaletteRow =
  | { readonly kind: "Recent"; readonly id: string; readonly words: string }
  | { readonly kind: "Action"; readonly id: string; readonly action: PaletteAction }
  | { readonly kind: "Found"; readonly id: string; readonly found: Found };

export type PaletteSection = { readonly title: string; readonly rows: readonly PaletteRow[] };

/** What was searched for before. */
export const recentTitle = "Recent";

/** People are listed between the titles and what titles are gathered in. */
const abovePeople = "music";
const mostPeople = 10;

const rowId = (found: Found) =>
  "item" in found
    ? `item-${found.server.machineIdentifier}-${found.item.ratingKey}`
    : `person-${found.server.machineIdentifier}-${found.person.id ?? found.person.path}`;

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
    answers: readonly ({ readonly server: VerifiedServer } & SearchResults)[],
  ): readonly FoundGroup[] =>
    searchGroups
      .flatMap(({ kind, label }): readonly FoundGroup[] => {
        const titles = {
          label,
          found: answers.flatMap(({ server, groups }) =>
            groups
              .filter((group) => group.kind === kind)
              .flatMap((group) => group.items.map((item): Found => ({ server, item }))),
          ),
        };
        if (kind !== abovePeople) return [titles];
        const people = answers.flatMap((answer) =>
          answer.people.map((person): Found => ({ server: answer.server, person })),
        );
        return [titles, { label: "People", found: people.slice(0, mostPeople) }];
      })
      .filter(({ found }) => found.length > 0),

  /** The address of a result, on the server it is on. */
  route: (found: Found): Route => {
    const page =
      "person" in found
        ? Palette.personPage(found.person)
        : (Palette.collectionPage(found.item) ??
          ({ kind: "Item", ratingKey: found.item.ratingKey } as const));
    return Route.on(page, found.server.machineIdentifier);
  },

  /** The page a collection opens; every other result opens as an item's details. */
  collectionPage: (item: MediaItem): Extract<Route, { readonly kind: "Collection" }> | undefined =>
    item.type === "collection"
      ? { kind: "Collection", ratingKey: item.ratingKey, title: item.title, about: item }
      : undefined,

  /** Their page, or what the server lists for somebody it has no number for, such as a director. */
  personPage: ({
    id,
    name,
    path,
    picture,
  }: FoundPerson): Extract<Route, { readonly kind: "Person" | "Hub" }> =>
    id === undefined
      ? { kind: "Hub", key: path, title: name }
      : { kind: "Person", id, name, picture },

  /** Rows in display order: recent searches before typing, matching actions, then results. Row ids are stable. */
  sections: (
    actions: readonly PaletteAction[],
    query: string,
    results: readonly FoundGroup[],
    recent: readonly string[] = [],
  ): readonly PaletteSection[] => {
    const matching = actions
      .filter((action) => Palette.matches(action, query))
      .map((action): PaletteRow => ({ kind: "Action", id: `action-${action.id}`, action }));
    return [
      ...(query.trim() === "" && recent.length > 0
        ? [
            {
              title: recentTitle,
              rows: recent.map((said): PaletteRow => ({
                kind: "Recent",
                id: `recent-${said}`,
                words: said,
              })),
            },
          ]
        : []),
      ...(matching.length > 0 ? [{ title: "Actions", rows: matching }] : []),
      ...results.map((group): PaletteSection => ({
        title: group.label,
        rows: group.found.map((found): PaletteRow => ({
          kind: "Found",
          id: rowId(found),
          found,
        })),
      })),
    ];
  },

  /** Arrow-key movement through `count` rows, wrapping at both ends. */
  move: (active: number, delta: 1 | -1, count: number) =>
    count === 0 ? 0 : (((active + delta) % count) + count) % count,
} as const;
