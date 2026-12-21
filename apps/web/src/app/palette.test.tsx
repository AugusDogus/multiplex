import { describe, expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import type { MediaItem } from "../client/library";
import { Palette, type PaletteAction } from "./palette";
import { ShortcutsDialog } from "./CommandPalette";

const noop = () => {};
const action = (id: string, label: string, extra: Partial<PaletteAction> = {}): PaletteAction => ({
  id,
  label,
  group: "Go to",
  icon: "home",
  run: noop,
  ...extra,
});
const actions: readonly PaletteAction[] = [
  action("home", "Home"),
  action("library-1", "Movies", { icon: "library", keywords: ["library"] }),
  action("library-2", "TV Shows", { icon: "library", keywords: ["library"] }),
  action("settings", "Settings", {
    group: "Actions",
    icon: "settings",
    keywords: ["theme", "sign", "out"],
  }),
  action("shortcuts", "Keyboard shortcuts", { group: "Actions", icon: "keyboard", keys: ["?"] }),
];
const item = (ratingKey: string, title: string): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title,
});

describe("command palette", () => {
  test("an empty query lists every action, Go to before Actions", () => {
    const sections = Palette.sections(actions, "", []);
    expect(sections.map((s) => s.title)).toEqual(["Go to", "Actions"]);
    expect(sections.flatMap((s) => s.rows.map((r) => r.id))).toEqual([
      "action-home",
      "action-library-1",
      "action-library-2",
      "action-settings",
      "action-shortcuts",
    ]);
  });

  test("each query word must start a word of the label or its keywords", () => {
    const ids = (query: string) =>
      Palette.sections(actions, query, []).flatMap((s) => s.rows.map((r) => r.id));
    expect(ids("mov")).toEqual(["action-library-1"]);
    expect(ids("library")).toEqual(["action-library-1", "action-library-2"]);
    expect(ids("sign out")).toEqual(["action-settings"]);
    expect(ids("SHORT")).toEqual(["action-shortcuts"]);
    expect(ids("ovies")).toEqual([]);
    expect(ids("  ")).toHaveLength(actions.length);
  });

  test("search results follow matching actions in the server's grouping", () => {
    const sections = Palette.sections(actions, "home", [
      {
        kind: "movies",
        label: "Movies",
        items: [item("10", "Home Alone"), item("11", "Homeward")],
      },
      { kind: "shows", label: "TV Shows", items: [item("20", "Homeland")] },
    ]);
    expect(sections.map((s) => s.title)).toEqual(["Go to", "Movies", "TV Shows"]);
    expect(sections.flatMap((s) => s.rows.map((r) => r.id))).toEqual([
      "action-home",
      "item-movies-10",
      "item-movies-11",
      "item-shows-20",
    ]);
  });

  test("arrow keys wrap at both ends and an empty list stays put", () => {
    expect(Palette.move(0, 1, 3)).toBe(1);
    expect(Palette.move(2, 1, 3)).toBe(0);
    expect(Palette.move(0, -1, 3)).toBe(2);
    expect(Palette.move(0, -1, 0)).toBe(0);
  });

  test("the shortcuts sheet lists playback and navigation keys", () => {
    const html = renderToStaticMarkup(<ShortcutsDialog onClose={noop} />);
    expect(html).toContain('class="web-palette"');
    for (const key of ["Space", "←", "→", "F", "M", "C", "/", "?", "Esc"])
      expect(html).toContain(`<kbd class="web-kbd">${key}</kbd>`);
    expect(html).toMatch(/<kbd class="web-kbd">(⌘|Ctrl)<\/kbd><kbd class="web-kbd">K<\/kbd>/);
    expect(html).toContain("Subtitles on or off");
  });
});
