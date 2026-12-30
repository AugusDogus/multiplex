import { afterAll, beforeAll, expect, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { Effect } from "effect";
import { Auth } from "./auth";
import { Browse, type BrowsePage, BrowseQuery } from "./browse";
import { ClientIdentity, Endpoints } from "./config";
import type { VerifiedServer } from "./discovery";
import { Library, listedRows } from "./library";

const emulator = startEmulator(0, { fixture: "stress" });
const origin = emulator.url.origin;
const ctx = { endpoints: Endpoints.emulator(origin), identity: ClientIdentity.make("browse") };
let server: VerifiedServer;

beforeAll(async () => {
  const pin = await Effect.runPromise(Auth.createPin(ctx));
  await Effect.runPromise(Auth.approveOnEmulator(ctx.endpoints, ctx.identity, pin.id));
  const { authToken } = await Effect.runPromise(Auth.checkPin(ctx, pin.id));
  if (authToken === null) throw new Error("The emulator did not approve the PIN");
  server = {
    name: "Local",
    machineIdentifier: "multiplex-local-pms",
    uri: origin,
    accessToken: authToken,
    local: true,
    relay: false,
  };
});
afterAll(() => emulator.stop());

const page = (query: BrowseQuery, section = "1") =>
  Effect.runPromise(Browse.page(ctx, server, section, { start: 0, size: 50, query }));

test("a section offers its own types, filters and sorts", async () => {
  const shows = await Effect.runPromise(Browse.types(ctx, server, "2"));
  expect(shows.map((t) => [t.id, t.title])).toEqual([
    ["2", "TV Shows"],
    ["3", "Seasons"],
    ["4", "Episodes"],
  ]);
  expect(shows[0]?.sorts.map((s) => s.title)).toContain("Date Viewed");
  expect(shows[0]?.filters.map((f) => f.title)).toEqual([
    "Genre",
    "Year",
    "Decade",
    "Content Rating",
    "Director",
    "Unwatched",
  ]);
});

const titled = ({ rows }: BrowsePage) =>
  rows.flatMap((row) => (row.kind === "Title" ? [row.item] : []));

test("titles sort A to Z by default, and the active sort turns around", async () => {
  const titles = titled(await page(BrowseQuery.empty)).map((i) => i.title);
  expect(titles).toEqual(titles.toSorted((a, b) => a.localeCompare(b)));
  const title = { key: "titleSort", title: "Title", defaultDirection: "asc" };
  const turned = BrowseQuery.withSort(BrowseQuery.empty, title);
  expect(titled(await page(turned)).map((i) => i.title)).toEqual(titles.toReversed());
  const year = { key: "year", title: "Year", defaultDirection: "desc" };
  expect(BrowseQuery.sortOf(BrowseQuery.withSort(turned, year))).toEqual({
    key: "year",
    direction: "desc",
  });
});

test("a filter narrows the list, and choosing it again clears it", async () => {
  const year = BrowseQuery.toggled(BrowseQuery.empty, "year", "2024");
  expect(titled(await page(year)).map((i) => i.year)).toEqual([2024]);
  expect(BrowseQuery.toggled(year, "year", "2024").filters).toEqual({});
  expect(BrowseQuery.toggled(year, "genre", "1").filters).toEqual({ year: "2024", genre: "1" });
});

test("a category opens as the same list its tile stands for", async () => {
  const [first] = await Effect.runPromise(Browse.categories(ctx, server, "1"));
  if (!first) throw new Error("the stress library has categories");
  const query = BrowseQuery.ofCategory(first.key);
  const items = titled(await page(query));
  expect(items.length).toBeGreaterThan(0);
  expect(items.every((i) => i.Genre?.some((g) => g.tag === first.title))).toBe(true);
});

test("a category key cannot smuggle Plex control parameters", () => {
  expect(BrowseQuery.ofCategory("/x?genre=4&X-Plex-Token=stolen&sort=year").filters).toEqual({
    genre: "4",
  });
});

test("Home shows the server's own rows, and a row lists everything in it", async () => {
  const hubs = await Effect.runPromise(Browse.homeHubs(ctx, server, 3));
  expect(hubs.map((h) => h.title)).toEqual(["Recently Added Movies", "Recently Added TV"]);
  const movies = hubs[0];
  if (movies?.key === undefined) throw new Error("the movies row has more to show");
  const all = await Effect.runPromise(
    Browse.hubPage(ctx, server, movies.key, { start: 0, size: 50 }),
  );
  expect(all.rows.length).toBe(10);
  expect(
    titled(all)
      .slice(0, 3)
      .map((i) => i.title),
  ).toEqual(movies.items.map((i) => i.title));
});

test("lists carry no credits; the full item does", async () => {
  const [row] = titled(await page(BrowseQuery.empty));
  expect(row?.Role).toBeUndefined();
  const full = await Effect.runPromise(Library.details(ctx, server, "101"));
  expect(full.Director?.[0]?.tag).toBe("Mara Voss");
  expect(full.Role?.[0]).toMatchObject({ tag: "Ana Reyes", role: "Captain" });
});

test("every row keeps its place, with an odd detail left out, or as one that cannot be shown", () => {
  const good = { ratingKey: "1", key: "/library/metadata/1", type: "movie", title: "First Light" };
  const rows = listedRows({
    MediaContainer: {
      Metadata: [
        good,
        { ...good, ratingKey: "2", year: 2024, rating: "none" },
        { title: "Odd" },
        7,
      ],
    },
  });
  expect(rows).toEqual([
    { kind: "Title", item: good },
    { kind: "Title", item: { ...good, ratingKey: "2", year: 2024 } },
    { kind: "Unshown", title: "Odd" },
    { kind: "Unshown", title: undefined },
  ]);
});
