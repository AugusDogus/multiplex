import { afterEach, beforeEach, expect, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { Effect } from "effect";
import { Auth, type Session } from "./auth";
import { ClientIdentity, Endpoints, type EmulatorEndpoints } from "./config";
import type { VerifiedServer } from "./discovery";
import { Friends } from "./home";
import { createWebClient, type WebClient } from "./index";
import type { MediaItem } from "./library";
import { Arbiter } from "./syncplay/arbiter";
import { SeatName } from "./syncplay/seatName";
import { Playlists } from "./playlists";
import { Progress, type ProgressEvent, type ProgressState } from "./progress";
import { Watchlist } from "./watchlist";

let emulator: ReturnType<typeof startEmulator>;
let endpoints: EmulatorEndpoints;
let client: WebClient;
let session: Session;
let server: VerifiedServer;
beforeEach(async () => {
  emulator = startEmulator(0);
  endpoints = Endpoints.emulator(emulator.url.origin);
  client = createWebClient({ endpoints, identity: ClientIdentity.make("roundtrip-browser") });
  const pin = await run(client.createPin());
  await run(Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id));
  const token = await run(client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 2000 }));
  session = await run(client.signIn(token));
  server = await run(client.discover(session));
});
afterEach(async () => {
  await emulator.stop();
});

const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(effect);

async function movie(ratingKey: string): Promise<MediaItem> {
  return run(client.details(server, ratingKey));
}

test("remove from Continue Watching drops a resumed item from the server's row", async () => {
  const first = await movie("101");
  await run(
    client.timeline(server, {
      ratingKey: first.ratingKey,
      key: first.key,
      state: "paused",
      timeMs: 30_000,
      durationMs: first.duration ?? 0,
    }),
  );
  const before = await run(client.continueWatching(server));
  expect(before.map((i) => i.ratingKey)).toContain("101");
  await run(client.removeFromContinueWatching(server, "101"));
  const after = await run(client.continueWatching(server));
  expect(after.map((i) => i.ratingKey)).not.toContain("101");
});

/** Plays an item through the player's own reporting, and waits for every report. */
async function play(item: MediaItem, events: readonly ProgressEvent[]) {
  let state: ProgressState = Progress.initial;
  for (const event of events) {
    const step = Progress.step(state, event);
    state = step.next;
    for (const report of step.reports)
      // oxlint-disable-next-line no-await-in-loop
      await run(client.timeline(server, { ratingKey: item.ratingKey, key: item.key, ...report }));
  }
}

test("playing an item to its end counts one view, and leaving a song early keeps its place", async () => {
  const film = await movie("101");
  const durationMs = film.duration ?? 0;
  const tick = (fraction: number, nowMs: number, paused = false): ProgressEvent => ({
    kind: "Tick",
    state: paused ? "paused" : "playing",
    timeMs: durationMs * fraction,
    durationMs,
    nowMs,
  });
  const toTheEnd = [0, 0.5, 0.9, 0.95].map((at, i) => tick(at, i * 10_000));
  await play(film, [...toTheEnd, tick(1, 40_000, true), { kind: "Stopped", nowMs: 41_000 }]);
  expect(await movie("101")).toMatchObject({ viewCount: 1, viewOffset: 0 });
  expect((await run(client.continueWatching(server))).map((i) => i.ratingKey)).not.toContain("101");

  // A jump straight to the end was still a viewing.
  const short = await movie("102");
  await play(short, [
    tick(0, 0),
    tick(0.01, 1200),
    tick(0.97, 2000),
    { kind: "Stopped", nowMs: 3000 },
  ]);
  expect(await movie("102")).toMatchObject({ viewCount: 1, viewOffset: 0 });

  const song = await movie("403");
  await play(song, [tick(0, 0), tick(0.95, 10_000), { kind: "Stopped", nowMs: 11_000 }]);
  expect(await movie("403")).toMatchObject({ viewCount: 0, viewOffset: durationMs * 0.95 });
});

test("section hubs, collections and their items decode from the emulator", async () => {
  const hubs = await run(client.sectionHubs(server, "1", 5));
  expect(hubs.map((h) => h.id)).toContain("movie.recentlyadded.1");
  expect(hubs.every((h) => h.items.length > 0)).toBe(true);
  // Sections the emulator has no hubs for are no hubs, not an error.
  expect(await run(client.sectionHubs(server, "999"))).toEqual([]);

  const collections = await run(client.collections(server, "1"));
  expect(collections).toMatchObject([
    { ratingKey: "901", title: "Sci-Fi Classics", childCount: 2 },
  ]);
  const items = await run(client.collectionItems(server, "901"));
  expect(items.map((i) => i.ratingKey)).toEqual(["101", "102"]);
  expect(await run(client.collections(server, "2"))).toEqual([]);
});

test("search finds a collection, which opens as its items", async () => {
  const { groups } = await run(client.search(server, "Sci-Fi Classics"));
  const [group, ...others] = groups;
  expect(others).toEqual([]);
  expect(group).toMatchObject({
    label: "Collections",
    items: [{ ratingKey: "901", title: "Sci-Fi Classics", childCount: 2 }],
  });
  expect(group?.items[0]?.thumb).toBeDefined();
  const items = await run(client.collectionItems(server, group?.items[0]?.ratingKey ?? ""));
  expect(items.map((i) => i.ratingKey)).toEqual(["101", "102"]);
});

test("a collection known by its number alone finds its cover through the library it is in", async () => {
  const items = await run(client.collectionItems(server, "901"));
  const found = await run(client.collectionOf(server, "901", items));
  expect(found).toMatchObject({ title: "Sci-Fi Classics", childCount: 2 });
  expect([found?.thumb, found?.art, found?.summary]).not.toContain(undefined);
  expect(await run(client.collectionOf(server, "999", items))).toBeUndefined();
  // Titles that name no library lead nowhere, which is no reason to fail.
  expect(await run(client.collectionOf(server, "901", []))).toBeUndefined();
});

test("search finds a person once, who is in what their page lists", async () => {
  const { people } = await run(client.search(server, "ana reyes"));
  expect(people).toMatchObject([{ name: "Ana Reyes", libraries: ["Movies", "TV Shows"] }]);
  const libraries = await run(client.libraries(server));
  const found = await run(client.appearances(server, people[0]?.id ?? "", libraries));
  expect(found.movies.length).toBeGreaterThan(0);
  expect(found.shows.length).toBeGreaterThan(0);

  const [director] = (await run(client.search(server, "mara voss"))).people;
  expect(director).toMatchObject({ name: "Mara Voss", id: undefined, libraries: ["Movies"] });
});

test("playlists: list, create, add, read back and delete", async () => {
  const lists = await run(client.playlists(server));
  expect(lists).toMatchObject([{ ratingKey: "801", title: "Friday Night", playlistType: "video" }]);

  const first = await movie("101");
  const second = await movie("102");
  const created = await run(client.createPlaylist(server, "Weekend", first));
  expect(created).toMatchObject({ title: "Weekend", playlistType: "video", leafCount: 1 });
  expect(Playlists.accepting(await run(client.playlists(server)), second)).toHaveLength(2);

  await run(client.addToPlaylist(server, created, second));
  const items = await run(client.playlistItems(server, created.ratingKey));
  expect(items.map((i) => i.ratingKey)).toEqual(["101", "102"]);

  // As its address opens it: by its number alone.
  expect(await run(client.playlist(server, created.ratingKey))).toMatchObject({
    title: "Weekend",
    leafCount: 2,
  });

  await run(client.deletePlaylist(server, created));
  expect((await run(client.playlists(server))).map((p) => p.ratingKey)).toEqual(["801"]);
});

test("the Discover watchlist round-trips through the emulator with the account token", async () => {
  const initial = await run(client.watchlist(session));
  expect(initial.map((e) => e.title)).toEqual(["Afterglow"]);
  // A library item names its Discover title through its plex:// GUID.
  const first = await movie("101");
  const key = Watchlist.keyOf(first);
  expect(key).toBe("101");
  if (key === undefined) throw new Error("fixture has a plex:// guid");
  expect(Watchlist.has(initial, key)).toBe(false);

  await run(client.addToWatchlist(session, key));
  const added = await run(client.watchlist(session));
  expect(Watchlist.has(added, key)).toBe(true);
  const [entry] = added;
  if (entry === undefined) throw new Error("watchlist has an entry");
  expect(Watchlist.match(entry, [first])?.ratingKey).toBe("101");

  await run(client.removeFromWatchlist(session, key));
  expect(Watchlist.has(await run(client.watchlist(session)), key)).toBe(false);
});

test("Watch Together friends merge plex.tv and Community without duplicates", async () => {
  const friends = await run(client.friends(session));
  expect(friends.map((f) => [f.id, f.title])).toEqual([
    [81, "Sam & Jo"],
    [82, "Alex"],
    [83, "Jordan"],
  ]);
  // The emulator's avatars are server paths, so none is loaded as an account avatar.
  expect(friends.map(Friends.avatar)).toEqual([undefined, undefined, undefined]);
});

test("commands in quick succession leave both devices of one account where the last one says", async () => {
  const room = await run(
    client.rooms.create(session, {
      title: "Quick",
      sourceUri: "server://local/library/metadata/101",
    }),
  );
  const join = () => run(client.syncplay(session, room));
  const [first, second] = [await join(), await join()];
  const name = SeatName.of(session.user.id, client.ctx.identity);
  expect([first.username(), second.username()]).toEqual([name, `${name}_`]);
  const together = (positionMs: number, paused: boolean) =>
    Promise.all(
      [first, second].map((device) =>
        run(
          device.waitUntil(`${positionMs}, paused ${paused}`, () => {
            const state = device.state();
            const at = Arbiter.positionAt(state, Date.now());
            return (
              state.authority.kind === "Confirmed" &&
              state.paused === paused &&
              Math.abs(at - positionMs) < 1_000
            );
          }),
        ),
      ),
    );
  // The server ignores a device until it acknowledges what came before.
  await run(first.seek(100_000));
  await run(first.seek(200_000));
  await together(200_000, true);
  for (const positionMs of [300_000, 400_000, 500_000])
    // oxlint-disable-next-line no-await-in-loop
    await run(second.seek(positionMs));
  await together(500_000, true);
  await run(second.setPaused(false, 500_000));
  await run(second.seek(600_000));
  await together(600_000, false);
  await run(first.seek(700_000));
  await run(first.setPaused(true, 700_000));
  await together(700_000, true);
  first.close();
  second.close();
});
