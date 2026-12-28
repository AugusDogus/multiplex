import { afterAll, beforeAll, expect, test } from "bun:test";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { artworkPng } from "./artwork";
import { readFilms } from "./films";
import { startEmulator } from "./index";

const folder = mkdtempSync(join(tmpdir(), "mpx-films-"));
let emulator: ReturnType<typeof startEmulator>;
let token: string;

const film = (title: string, more: object = {}) => ({
  title,
  year: 2010,
  seconds: 6,
  summary: `About ${title}.`,
  director: "Someone Real",
  poster: "poster.png",
  art: "art.png",
  ...more,
});

beforeAll(async () => {
  writeFileSync(join(folder, "poster.png"), artworkPng("a", 200, 300));
  writeFileSync(join(folder, "art.png"), artworkPng("b", 320, 180));
  mkdirSync(join(folder, "one"));
  for (const i of [0, 1, 2]) writeFileSync(join(folder, "one", `${i}.ts`), `segment ${i}`);
  writeFileSync(
    join(folder, "films.json"),
    JSON.stringify([film("One", { video: "one", resume: 2 }), film("Two")]),
  );
  emulator = startEmulator(0, { films: folder });
  const pin = await (await fetch(at("/api/v2/pins"), { method: "POST" })).json();
  await fetch(at(`/emulate/pins/${pin.id}/approve`), { method: "POST" });
  token = `local-token-${pin.id}`;
});
afterAll(async () => {
  await emulator.stop();
  rmSync(folder, { recursive: true });
});

const at = (path: string) => new URL(path, emulator.url);
const get = (path: string) => fetch(at(path), { headers: { "X-Plex-Token": token } });

test("the films replace the made-up movies, with nothing invented about them", async () => {
  const { MediaContainer } = await (await get("/library/sections/1/all")).json();
  expect(MediaContainer.Metadata.map((m: { title: string }) => m.title)).toEqual(["One", "Two"]);
  const { MediaContainer: page } = await (
    await get("/library/metadata/101?includeMarkers=1&includeChapters=1")
  ).json();
  expect(page.Metadata[0]).toMatchObject({
    title: "One",
    summary: "About One.",
    duration: 6000,
    viewOffset: 2000,
    Director: [{ tag: "Someone Real" }],
  });
  for (const key of ["rating", "audienceRating", "contentRating", "Role", "Marker", "Chapter"])
    expect(page.Metadata[0]).not.toHaveProperty(key);
});

/** The type and size of the picture at a path. */
const size = async (path: string) => {
  const response = await get(path);
  const { width, height } = await new Bun.Image(await response.bytes()).metadata();
  return [response.headers.get("Content-Type"), width, height];
};

const transcode = (kind: string, query: string) =>
  size(`/photo/:/transcode?url=/library/metadata/101/${kind}/1700000000&${query}`);

test("pictures are the film's own, fitted to the size asked for", async () => {
  expect(await transcode("thumb", "width=100&height=150")).toEqual(["image/png", 100, 150]);
  expect(await transcode("art", "width=160&height=90&format=jpeg")).toEqual([
    "image/jpeg",
    160,
    90,
  ]);
});

test("a film with video streams all of it once; one without plays the usual clip", async () => {
  const start = async (id: string) =>
    (await get(`/video/:/transcode/universal/start.m3u8?path=/library/metadata/${id}`)).text();
  const own = await start("101");
  expect(own.match(/^\/video\/films\/101\/\d+\.ts$/gm)).toHaveLength(3);
  expect(own).not.toContain("DISCONTINUITY");
  expect(await (await get("/video/films/101/2.ts")).text()).toBe("segment 2");
  expect(await start("102")).toContain("/video/segments/0.ts");
});

test("a mistake in films.json says where it is", () => {
  const bad = mkdtempSync(join(tmpdir(), "mpx-films-bad-"));
  writeFileSync(join(bad, "films.json"), JSON.stringify([{ title: "No year" }]));
  expect(() => readFilms(bad)).toThrow("is not a list of films");
  rmSync(bad, { recursive: true });
});
