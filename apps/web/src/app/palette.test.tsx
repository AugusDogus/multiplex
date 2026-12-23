import { describe, expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import { Palette, type PaletteAction } from "./palette";
import { ShortcutsDialog } from "./CommandPalette";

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

const ids = (query: string) =>
  Palette.sections(actions, query, []).flatMap((s) => s.rows.map((r) => r.id));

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
      },
      {
        server: cabin,
        groups: [
          { kind: "movies", label: "Movies", items: [item("10", "Homeward")] },
          { kind: "shows", label: "TV Shows", items: [item("20", "Homeland")] },
        ],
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

  test("arrow keys wrap at both ends and an empty list stays put", () => {
    expect(Palette.move(0, 1, 3)).toBe(1);
    expect(Palette.move(2, 1, 3)).toBe(0);
    expect(Palette.move(0, -1, 3)).toBe(2);
    expect(Palette.move(0, -1, 0)).toBe(0);
  });

  test("the shortcuts sheet lists playback and navigation keys", () => {
    const html = renderToStaticMarkup(<ShortcutsDialog onClose={noop} />);
    expect(html).toContain('aria-label="Keyboard shortcuts"');
    for (const key of ["Space", "←", "→", "F", "M", "C", "/", "?", "Esc"])
      expect(html).toContain(`>${key}</kbd>`);
    expect(html).toMatch(/>(⌘|Ctrl)<\/kbd><kbd[^>]*>K<\/kbd>/);
    expect(html).toContain("Toggle subtitles");
  });
});
