import { afterEach, beforeEach, expect, spyOn, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { Effect, Result } from "effect";
import { Auth, type Session } from "./auth";
import { ClientIdentity, Endpoints, type EmulatorEndpoints } from "./config";
import { Discovery } from "./discovery";
import { PinExpired, ServerUnreachable } from "./errors";
import { createWebClient, type WebClient } from "./index";
import { Library, type MediaItem } from "./library";
import { SidebarPins } from "./pinnedSources";
import type { MediaEnvironment } from "./playback";
import { SeatName } from "./syncplay/seatName";

let emulator: ReturnType<typeof startEmulator>;
let endpoints: EmulatorEndpoints;
beforeEach(() => {
  emulator = startEmulator(0);
  endpoints = Endpoints.emulator(emulator.url.origin);
});
afterEach(async () => {
  await emulator.stop();
});

const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(effect);

const nameOf = (session: Session, client: WebClient) =>
  SeatName.of(session.user.id, client.ctx.identity);

const browser: MediaEnvironment = {
  decodingInfo: () => Promise.resolve({ supported: true, smooth: true }),
  canPlayNativeHls: false,
  mseSupported: true,
  hdrScreen: true,
};

/** A human at plex.tv/link stands between PIN creation and polling; the emulator plays that part. */
async function signIn(client: WebClient): Promise<Session> {
  const pin = await run(client.createPin());
  expect(pin.authToken).toBeNull();
  await run(Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id));
  const token = await run(client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 2000 }));
  return run(client.signIn(token));
}

function find(items: readonly MediaItem[], type: string) {
  const item = items.find((i) => i.type === type);
  if (!item) throw new Error(`Fixture has no ${type}`);
  return item;
}

test("two browsers sign in, discover, browse five kinds and Watch Together with zero Multiplex backend", async () => {
  const fetchSpy = spyOn(globalThis, "fetch");
  const [alice, bob] = ["alice-browser", "bob-browser"].map((id) =>
    createWebClient({ endpoints, identity: ClientIdentity.make(id) }),
  );
  if (!alice || !bob) throw new Error("two clients");

  // 1. Direct PIN auth, independently.
  const [aliceSession, bobSession] = await Promise.all([signIn(alice), signIn(bob)]);
  expect(aliceSession.user.id).not.toBe(bobSession.user.id);

  // 2. Discovery verified by machine ID.
  const [server, bobServer] = await Promise.all([
    run(alice.discover(aliceSession)),
    run(bob.discover(bobSession)),
  ]);
  expect(server.machineIdentifier).toBe("multiplex-local-pms");
  expect(bobServer.machineIdentifier).toBe(server.machineIdentifier);
  expect(server.uri).toBe(emulator.url.origin);

  // 3. All five media kinds, plus the DVR channel lineup and TV hierarchy.
  const libraries = await run(alice.libraries(server));
  expect(libraries.map((l) => l.kind)).toEqual(["movies", "tv", "liveTv", "music", "photos"]);
  for (const library of libraries) expect(library.items.length).toBeGreaterThan(0);
  const items = libraries.flatMap((l) => l.items);
  const channels = await run(alice.channels(server));
  expect(channels).toMatchObject([{ id: "301", vcn: "1", callSign: "MPX" }]);
  const show = find(items, "show");
  const [season] = await run(alice.children(server, show.ratingKey));
  expect(season?.type).toBe("season");
  const episodes = await run(alice.children(server, season?.ratingKey ?? ""));
  expect(episodes.map((e) => e.type)).toEqual(["episode", "episode"]);

  // A library of music lists its artists; the songs come with each.
  const [song] = await run(alice.songs(server, find(items, "artist").ratingKey));
  expect(song).toMatchObject({ type: "track", title: "Third Harmonic" });

  // 4. Playback intents per kind; the movie manifest really loads with waitForSegments=1.
  const viewport = { width: 1280, height: 720 };
  const movie = find(items, "movie");
  const moviePlan = await run(alice.plan(server, movie, browser, { offsetSeconds: 5.5, viewport }));
  expect(moviePlan).toMatchObject({
    kind: "Hls",
    engine: "hls.js",
    live: false,
    startSeconds: 5.5,
  });
  if (moviePlan.kind !== "Hls") throw new Error("movie should be HLS");
  expect(new URL(moviePlan.url).searchParams.get("waitForSegments")).toBe("1");
  const manifest = await (await fetch(moviePlan.url)).text();
  expect(manifest).toContain("#EXT-X-ENDLIST");
  expect(manifest).toContain("TIME-OFFSET=5.5");
  const plans = await Promise.all(
    [episodes[0] ?? show, find(items, "channel"), song ?? show].map((item) =>
      run(alice.plan(server, item, browser, { offsetSeconds: 0, viewport })),
    ),
  );
  expect(plans.map((p) => p.kind)).toEqual(["Hls", "Hls", "Direct"]);
  const photo = Library.photoUrl(server, find(items, "photo"), viewport);
  expect((await run(alice.image(server, photo ?? ""))).type).toStartWith("image/");
  expect(plans[1]).toMatchObject({ live: true });
  expect(plans[2]).toMatchObject({ media: "audio", mimeType: "audio/mpeg" });
  expect((await fetch(plans[1]?.kind === "Hls" ? plans[1].url : "")).ok).toBe(true);

  // 5. Room CRUD straight against Watch Together.
  const room = await run(
    alice.rooms.create(aliceSession, {
      title: "Movie Night",
      sourceUri: `server://${server.machineIdentifier}${movie.key}`,
    }),
  );
  const joined = await run(bob.rooms.join(bobSession, room.id));
  expect(joined.users.map((u) => u.id)).toEqual([aliceSession.user.id, bobSession.user.id]);
  expect((await run(bob.rooms.list(bobSession))).map((r) => r.id)).toContain(room.id);

  // 6. Two SyncPlay peers.
  const [a, b] = await Promise.all([
    run(alice.syncplay(aliceSession, room)),
    run(bob.syncplay(bobSession, joined)),
  ]);
  const names = [nameOf(aliceSession, alice), nameOf(bobSession, bob)];
  const seated = (s: typeof a) => names.every((n) => s.seats().has(n));
  await run(
    Effect.all([
      a.waitUntil("both seats", () => seated(a)),
      b.waitUntil("both seats", () => seated(b)),
    ]),
  );
  await run(Effect.all([a.setReady(true), b.setReady(true)]));
  const allReady = (s: typeof a) => names.every((n) => s.seats().get(n)?.isReady === true);
  await run(
    Effect.all([a.waitUntil("ready", () => allReady(a)), b.waitUntil("ready", () => allReady(b))]),
  );

  // 7. Conflicting seeks both claim commandId 1; the server keeps one and both converge on it.
  await run(Effect.all([a.seek(30_000), b.seek(75_000)]));
  const settled = (s: typeof a) =>
    s.state().commandId === 1 && s.state().authority.kind === "Confirmed";
  await run(
    Effect.all([
      a.waitUntil("seek settles", () => settled(a)),
      b.waitUntil("seek settles", () => settled(b)),
    ]),
  );
  expect(a.state().positionMs).toBe(b.state().positionMs);
  expect([30_000, 75_000]).toContain(a.state().positionMs);

  // 8. Play propagates with the next monotonic id.
  await run(a.setPaused(false, a.state().positionMs));
  await run(b.waitUntil("play", () => b.state().commandId === 2 && !b.state().paused));

  // 9. Bob drops; Alice seeks while he is away; Bob reconnects to the latest state.
  b.close();
  await run(a.waitUntil("bob left", () => !a.seats().has(nameOf(bobSession, bob))));
  await run(a.seek(90_000));
  await run(a.waitUntil("seek confirmed", () => a.state().authority.kind === "Confirmed"));
  await run(b.reconnect());
  await run(b.waitUntil("caught up", () => b.state().commandId === 3));
  expect(Math.abs(b.state().positionMs - 90_000)).toBeLessThan(1500);
  expect(b.state().paused).toBe(false);
  await run(a.waitUntil("bob back", () => seated(a)));

  a.close();
  b.close();
  await run(alice.rooms.leave(aliceSession, room.id));

  // Every HTTP call went to the configured Plex endpoints (here, the emulator). No Multiplex backend.
  const origins = new Set(
    fetchSpy.mock.calls.map(
      ([input]) => new URL(input instanceof Request ? input.url : String(input)).origin,
    ),
  );
  expect([...origins]).toEqual([emulator.url.origin]);
  fetchSpy.mockRestore();
});

test("discovery fails closed when the advertised server is offline", async () => {
  const client = createWebClient({ endpoints, identity: ClientIdentity.make("offline-browser") });
  const session = await signIn(client);
  await fetch(new URL("/emulate/fault", endpoints.origin), {
    method: "POST",
    body: JSON.stringify({ staleResources: true }),
  });
  const result = await run(Effect.result(Discovery.firstServer(client.ctx, session.token)));
  expect(Result.isFailure(result)).toBe(true);
  if (Result.isSuccess(result)) return;
  if (!(result.failure instanceof ServerUnreachable)) throw result.failure;
  expect(result.failure).toMatchObject({ machineIdentifier: "multiplex-local-pms" });
  expect(result.failure.attempts).toHaveLength(1);
  expect(result.failure.attempts[0]?.outcome).toStartWith(
    "unreachable: Verify Plex Media Server identity: could not reach",
  );
});

test("PIN polling goes on after a poll the network dropped", async () => {
  const client = createWebClient({ endpoints, identity: ClientIdentity.make("dozing-browser") });
  const pin = await run(client.createPin());
  await run(Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id));
  const fetchSpy = spyOn(globalThis, "fetch").mockRejectedValueOnce(new TypeError("offline"));
  const result = await run(
    Effect.result(client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 2000 })),
  );
  fetchSpy.mockRestore();
  expect(result).toMatchObject({ _tag: "Success", success: expect.any(String) });
});

test("PIN polling reports expiry instead of hanging", async () => {
  const client = createWebClient({ endpoints, identity: ClientIdentity.make("slow-browser") });
  const pin = await run(client.createPin());
  const result = await run(
    Effect.result(client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 50 })),
  );
  expect(Result.isFailure(result) && result.failure).toBeInstanceOf(PinExpired);
});

test("a PIN Plex has dropped says that the sign-in ran out and how to go on", async () => {
  const client = createWebClient({ endpoints, identity: ClientIdentity.make("late-browser") });
  const result = await run(
    Effect.result(client.waitForToken(987_654_321, { intervalMs: 10, timeoutMs: 2000 })),
  );
  if (Result.isSuccess(result)) throw new Error("A PIN that does not exist gave a token.");
  expect(result.failure).toBeInstanceOf(PinExpired);
  expect(result.failure.message).toBe(
    "This sign-in ran out or was already used. Nothing was saved. Sign in with Plex again to get a new one.",
  );
  expect(result.failure.detail).toContain("HTTP 404");
});

const titles = (pins: readonly { readonly title?: string }[]) => pins.map((p) => p.title);

test("sidebar pins sync through the emulator's clients API: read, pin, unpin", async () => {
  const client = createWebClient({ endpoints, identity: ClientIdentity.make("pins-browser") });
  const session = await signIn(client);
  const server = await run(client.discover(session));

  const pinned = await run(client.getPinnedSources(session));
  expect(titles(pinned)).toEqual(["Movies", "TV Shows"]);
  const tv = pinned[1];
  if (!tv) throw new Error("fixture pins TV Shows");

  await run(client.togglePinnedSource(session, tv, "unpin"));
  expect(titles(await run(client.getPinnedSources(session)))).toEqual(["Movies"]);

  const sections = await run(client.libraries(server));
  const music = sections.find((l) => l.kind === "music");
  if (!music) throw new Error("fixture has music");
  const source = SidebarPins.forSection(server, music.section, true);
  expect(titles(await run(client.togglePinnedSource(session, source, "pin")))).toEqual([
    "Movies",
    music.section.title,
  ]);
  expect(titles(await run(client.getPinnedSources(session)))).toEqual([
    "Movies",
    music.section.title,
  ]);
});
