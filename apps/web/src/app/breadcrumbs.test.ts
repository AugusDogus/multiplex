import { describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import type { MediaItem } from "../client/library";
import { breadcrumbs } from "./breadcrumbs";
import type { Stage, View } from "./page";

const at = (stage: Stage, view: View = { kind: "Home" }, library?: string) =>
  breadcrumbs(
    { stage, view },
    undefined,
    library,
    fromPartial({
      server: { machineIdentifier: "haus" },
      libraries: [
        { kind: "tv", section: { key: "2", type: "show", title: "TV Shows" }, items: [] },
      ],
    }),
    fromPartial({}),
    fromPartial({}),
  ).map(({ label, href }) => [label, href]);

const item = (fields: Partial<MediaItem>): Stage => ({
  kind: "Details",
  item: fromPartial({ ratingKey: "1", librarySectionID: 2, ...fields }),
});

describe("the way up from a page", () => {
  test("a season leads to its show, and an episode to both", () => {
    const season = { type: "season", title: "Season 1", parentRatingKey: "201" };
    expect(at(item({ ...season, parentTitle: "Orbital" }))).toEqual([
      ["TV Shows", "/library?section=2&server=haus"],
      ["Orbital", "/item/201?server=haus"],
      ["Season 1", undefined],
    ]);
    const episode = item({
      type: "episode",
      title: "Orbit 1",
      grandparentRatingKey: "201",
      grandparentTitle: "Orbital",
      parentRatingKey: "202",
      parentTitle: "Season 1",
    });
    expect(at(episode).map(([label]) => label)).toEqual([
      "TV Shows",
      "Orbital",
      "Season 1",
      "Orbit 1",
    ]);
  });

  test("a collection stands under its library, or under its own name while that is unknown", () => {
    const view: View = { kind: "Collection", ratingKey: "901", title: "Sci-Fi Classics" };
    expect(at({ kind: "None" }, view, "Movies")).toEqual([["Movies", undefined]]);
    expect(at({ kind: "None" }, view)).toEqual([["Sci-Fi Classics", undefined]]);
  });
});
