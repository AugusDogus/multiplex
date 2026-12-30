import { describe, expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import type { FoundPerson } from "../client/people";
import { Palette, type PaletteAction } from "./palette";
import { ShortcutsDialog, subtitle, SearchNews } from "./CommandPalette";

const noop = () => {};
const action = (id: string, label: string, keywords: readonly string[] = []): PaletteAction => ({
  id,
  label,
  icon: "home",
  keywords,
  run: noop,
});
const actions: readonly PaletteAction[] = [
  action("home", "Go to Home", ["navigation"]),
  action("watchlist", "Open Watchlist", ["saved", "later"]),
  action("theme-dark", "Use dark mode", ["theme", "appearance"]),
];
const server = (name: string): VerifiedServer => ({
  name,
  machineIdentifier: name.toLowerCase(),
  uri: "https://example.plex.direct:32400",
  accessToken: "token",
  local: true,
  relay: false,
});
const item = (ratingKey: string, title: string): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title,
});

const person: FoundPerson = {
  name: "Homer Vale",
  id: "5",
  path: "/library/sections/1/all?actor=5",
  picture: "https://people.invalid/5.jpg",
  libraries: ["Movies", "TV Shows"],
};

const ids = (query: string) =>
  Palette.sections(actions, query, []).flatMap((s) => s.rows.map((r) => r.id));

const news = (props: Partial<Parameters<typeof SearchNews>[0]>) =>
  renderToStaticMarkup(
    <SearchNews results={{ kind: "Idle" }} query="light" isEmpty={false} {...props} />,
  );

describe("command palette", () => {
  test("an empty query lists every action", () => {
    expect(ids("")).toEqual(["action-home", "action-watchlist", "action-theme-dark"]);
    expect(ids("  ")).toHaveLength(actions.length);
  });

  test("each query word must start a word of the label or its keywords", () => {
    expect(ids("ho")).toEqual(["action-home"]);
    expect(ids("DARK theme")).toEqual(["action-theme-dark"]);
    expect(ids("ome")).toEqual([]);
  });

  test("results from every server share one list, each naming its server", () => {
    const haus = server("Haus");
    const cabin = server("Cabin");
    const found = Palette.merge([
      {
        server: haus,
        groups: [{ kind: "movies", label: "Movies", items: [item("10", "Home Alone")] }],
        people: [],
      },
      {
        server: cabin,
        groups: [
          { kind: "movies", label: "Movies", items: [item("10", "Homeward")] },
          { kind: "shows", label: "TV Shows", items: [item("20", "Homeland")] },
        ],
        people: [],
      },
    ]);
    const sections = Palette.sections(actions, "home", found);
    expect(sections.map((s) => s.title)).toEqual(["Actions", "Movies", "TV Shows"]);
    // The same key on two servers is two different titles.
    expect(sections.flatMap((s) => s.rows.map((r) => r.id))).toEqual([
      "action-home",
      "item-haus-10",
      "item-cabin-10",
      "item-cabin-20",
    ]);
    expect(found[0]?.found.map((f) => f.server.name)).toEqual(["Haus", "Cabin"]);
  });

  test("groups keep one order, whichever server had them", () => {
    const collection: MediaItem = {
      ...item("30", "Home Movies"),
      key: "/library/collections/30/children",
      type: "collection",
      childCount: 4,
    };
    const cabin = server("Cabin");
    const found = Palette.merge([
      {
        server: server("Haus"),
        groups: [{ kind: "photos", label: "Photos", items: [item("40", "Home")] }],
        people: [person],
      },
      {
        server: cabin,
        groups: [
          { kind: "music", label: "Music", items: [item("50", "Homework")] },
          { kind: "collections", label: "Collections", items: [collection] },
        ],
        people: [person],
      },
    ]);
    expect(found.map((group) => group.label)).toEqual(["Music", "People", "Collections", "Photos"]);
    // The result keeps the server it came from, which is where it opens.
    expect(found[2]?.found).toEqual([{ server: cabin, item: collection }]);
    // The same number on two servers is two different people.
    const rows = Palette.sections([], "home", found).flatMap((section) => section.rows);
    expect(rows.map((row) => row.id)).toEqual([
      "item-cabin-50",
      "person-haus-5",
      "person-cabin-5",
      "item-cabin-30",
      "item-haus-40",
    ]);
    expect(subtitle(collection)).toBe("4 items · Collection");
  });

  test("a collection opens its own page and other results do not", () => {
    const collection: MediaItem = { ...item("30", "Home Movies"), type: "collection" };
    expect(Palette.collectionPage(collection)).toEqual({
      kind: "Collection",
      ratingKey: "30",
      title: "Home Movies",
      about: collection,
    });
    expect(Palette.collectionPage(item("10", "Home Alone"))).toBeUndefined();
  });

  test("a person opens their page, and a director without a number what the server lists", () => {
    expect(Palette.personPage(person)).toEqual({
      kind: "Person",
      id: "5",
      name: "Homer Vale",
      picture: "https://people.invalid/5.jpg",
    });
    const path = "/library/sections/1/all?director=5";
    expect(Palette.personPage({ ...person, id: undefined, path })).toEqual({
      kind: "Hub",
      key: path,
      title: "Homer Vale",
    });
  });

  test("arrow keys wrap at both ends and an empty list stays put", () => {
    expect(Palette.move(0, 1, 3)).toBe(1);
    expect(Palette.move(2, 1, 3)).toBe(0);
    expect(Palette.move(0, -1, 3)).toBe(2);
    expect(Palette.move(0, -1, 0)).toBe(0);
  });

  test("search says that it is under way, that there is nothing, and who did not answer", () => {
    const found = { kind: "Found", query: "light", groups: [], failed: [] } as const;
    expect(news({ query: "" })).toBe("");
    // Before the first search, and while the next word is typed.
    expect(news({})).toContain("Searching your servers");
    expect(news({ results: { ...found, query: "lig" } })).toContain("Searching your servers");
    expect(news({ results: found })).toBe("");
    expect(news({ results: found, isEmpty: true })).toContain("No results for “light”");
    expect(news({ results: { ...found, failed: ["Cabin"] } })).toContain("Could not search Cabin.");
    const problem = { text: "It does not answer." };
    expect(news({ results: { kind: "Failed", query: "light", problem } })).toContain(
      "Could not search. It does not answer.",
    );
  });

  test("the shortcuts sheet lists playback and navigation keys", () => {
    const html = renderToStaticMarkup(<ShortcutsDialog onClose={noop} />);
    expect(html).toContain('aria-label="Keyboard shortcuts"');
    for (const key of [
      "Space",
      "←",
      "→",
      "↑",
      "↓",
      "Shift →",
      "Home",
      "F",
      "M",
      "C",
      "/",
      "?",
      "Esc",
    ])
      expect(html).toContain(`>${key}</kbd>`);
    expect(html).toMatch(/>(⌘|Ctrl)<\/kbd><kbd[^>]*>K<\/kbd>/);
    expect(html).toContain("Toggle subtitles");
  });
});
