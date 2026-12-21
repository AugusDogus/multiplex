import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result, Schema as S } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import { NetworkError, SidebarSettingsUnreadable } from "./errors";
import type { VerifiedServer } from "./discovery";
import { SidebarPins } from "./pinnedSources";

const live = { endpoints: Endpoints.live(), identity: ClientIdentity.make("pins-test") };
const emulator = {
  endpoints: Endpoints.emulator("http://127.0.0.1:32401"),
  identity: ClientIdentity.make("pins-test"),
};
const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(Effect.result(effect));

const machine = "haus-pms";
const pin = (directoryID: string, title: string, sourceType: string) => ({
  key: `source--${sourceType}--${machine}--com.plexapp.plugins.library--${directoryID}`,
  sourceType,
  machineIdentifier: machine,
  providerIdentifier: "com.plexapp.plugins.library",
  directoryID,
  title,
  serverFriendlyName: "Augie's Haus",
  isFullOwnedServer: true,
  directoryIcon: "/:/resources/show.png",
});

/** What Plex Web keeps beside the pins; none of it may be lost on a write. */
const unknownKeys = {
  homeSettings: { hubs: [{ key: "home.continue", visible: true }] },
  recentSearches: [{ query: "futurama", pivot: "top" }],
};

type Call = { readonly url: URL; readonly init: RequestInit | undefined };
let restore: (() => void) | undefined;
afterEach(() => {
  restore?.();
  restore = undefined;
});

const Envelope = S.fromJsonString(
  S.Struct({
    value: S.fromJsonString(
      S.Array(S.Struct({ id: S.String, type: S.String, value: S.String, hidden: S.Boolean })),
    ),
  }),
);
const decodeEnvelope = S.decodeUnknownSync(Envelope);

/** A fake clients.plex.tv that stores the `experience` setting like the real one. */
function account(experience: unknown) {
  let stored = JSON.stringify(experience);
  const calls: Call[] = [];
  const fake = (input: RequestInfo | URL, init?: RequestInit) => {
    const url = new URL(input instanceof Request ? input.url : String(input));
    calls.push({ url, init });
    if (init?.method === "POST") {
      const entry = decodeEnvelope(init.body).value.find((e) => e.id === "experience");
      if (entry) stored = entry.value;
      return Promise.resolve(Response.json({}));
    }
    return Promise.resolve(
      Response.json({
        id: 1,
        username: "augie",
        settings: [
          { id: "other", type: "json", value: "{}", hidden: true },
          { id: "experience", type: "json", value: stored, hidden: true },
        ],
      }),
    );
  };
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
  restore = () => spy.mockRestore();
  return { calls, stored: (): unknown => JSON.parse(stored) };
}

const headers = (call: Call | undefined) => new Headers(call?.init?.headers);

describe("GET /api/v2/user sidebar pins", () => {
  test("reads pinnedSources from clients.plex.tv in the account's exact order", async () => {
    const { calls } = account({
      ...unknownKeys,
      sidebarSettings: {
        hasCompletedSetup: true,
        pinnedSources: [
          pin("4", "Anime", "tv"),
          pin("1", "Movies", "movies"),
          pin("2", "TV Shows", "tv"),
          pin("4", "Anime again", "tv"),
          { title: "Not a source" },
        ],
      },
    });
    const pinned = Result.getOrThrow(await run(SidebarPins.get(live, "account-token")));
    expect(pinned.map((p) => [p.directoryID, p.title, p.sourceType])).toEqual([
      ["4", "Anime", "tv"],
      ["1", "Movies", "movies"],
      ["2", "TV Shows", "tv"],
    ]);
    // Unknown fields travel with each pin.
    expect(pinned[0]?.directoryIcon).toBe("/:/resources/show.png");

    const url = calls[0]?.url;
    expect(url?.origin).toBe("https://clients.plex.tv");
    expect(url?.pathname).toBe("/api/v2/user");
    expect(Object.fromEntries(url?.searchParams ?? [])).toEqual({
      includeSubscriptions: "1",
      includeProviders: "1",
      includeSettings: "1",
      includeSharedSettings: "1",
    });
    expect(headers(calls[0]).get("X-Plex-Token")).toBe("account-token");
    expect(headers(calls[0]).get("X-Plex-Product")).toBe("Plex Web");
    expect(headers(calls[0]).get("Accept")).toBe("application/json");
    expect(headers(calls[0]).get("X-Plex-Client-Identifier")).toBe("pins-test");
  });

  test("the emulator origin serves the clients API itself", async () => {
    const { calls } = account({ sidebarSettings: { pinnedSources: [] } });
    await run(SidebarPins.get(emulator, "t"));
    expect(calls[0]?.url.origin).toBe("http://127.0.0.1:32401");
  });

  test("an account without an experience setting has no pins", () => {
    expect(SidebarPins.parse({ settings: [] })).toEqual({ setting: { kind: "Unset" }, pinned: [] });
    expect(SidebarPins.parse({ settings: [{ id: "other", type: "json", value: "{}" }] })).toEqual({
      setting: { kind: "Unset" },
      pinned: [],
    });
  });

  test("a missing settings array or malformed experience entry is unreadable, never unset", () => {
    const malformed: readonly unknown[] = [
      { id: "experience", type: "json", value: "not json" },
      { id: "experience", type: "json", value: "[1]" },
      { id: "experience", type: "json" },
      { id: "experience", type: "json", value: 7 },
      { id: "experience", type: "text", value: "{}" },
      { id: "experience", value: "{}" },
    ];
    expect(SidebarPins.parse({})).toEqual({
      setting: { kind: "Unreadable", reason: "missing settings array" },
      pinned: [],
    });
    for (const entry of malformed) {
      const state = SidebarPins.parse({ settings: [entry] });
      expect(state.setting.kind).toBe("Unreadable");
      expect(state.pinned).toEqual([]);
    }
  });

  test("offline is a typed failure the caller can degrade from", async () => {
    const spy = spyOn(globalThis, "fetch").mockImplementation(
      Object.assign(() => Promise.reject(new TypeError("Failed to fetch")), {
        preconnect: globalThis.fetch.preconnect,
      }),
    );
    restore = () => spy.mockRestore();
    const result = await run(SidebarPins.get(live, "t"));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(NetworkError);
  });
});

const server: VerifiedServer = {
  name: "Augie's Haus",
  machineIdentifier: machine,
  uri: "https://haus.plex.direct:32400",
  accessToken: "t",
  local: true,
  relay: false,
};

/** Toggling a pin against `body` fails as unreadable and never POSTs. */
const refusesToWrite = (body: unknown) => async () => {
  const calls: Call[] = [];
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(
      (input: RequestInfo | URL, init?: RequestInit) => {
        calls.push({ url: new URL(String(input)), init });
        return Promise.resolve(Response.json(body));
      },
      { preconnect: globalThis.fetch.preconnect },
    ),
  );
  restore = () => spy.mockRestore();
  const movies = SidebarPins.forSection(server, { key: "1", type: "movie", title: "Movies" }, true);
  const result = await run(SidebarPins.toggle(live, "t", movies, "pin"));
  expect(Result.isFailure(result) && result.failure).toBeInstanceOf(SidebarSettingsUnreadable);
  expect(calls.some((c) => c.init?.method === "POST")).toBe(false);
};

describe("POST /api/v2/user/settings?sharedSettings=1", () => {
  test("pin then unpin round-trips, keeping every other experience field", async () => {
    const original = {
      ...unknownKeys,
      sidebarSettings: {
        hasCompletedSetup: false,
        collapsed: true,
        pinnedSources: [pin("1", "Movies", "movies")],
      },
    };
    const plex = account(original);
    const anime = SidebarPins.forSection(server, { key: "4", type: "show", title: "Anime" }, true);

    const pinned = Result.getOrThrow(
      await run(SidebarPins.toggle(live, "account-token", anime, "pin")),
    );
    expect(pinned.map((p) => p.title)).toEqual(["Movies", "Anime"]);
    expect(plex.stored()).toEqual({
      ...unknownKeys,
      sidebarSettings: {
        hasCompletedSetup: false,
        collapsed: true,
        pinnedSources: [pin("1", "Movies", "movies"), anime],
      },
    });

    const post = plex.calls.find((c) => c.init?.method === "POST");
    expect(post?.url.href).toBe("https://clients.plex.tv/api/v2/user/settings?sharedSettings=1");
    expect(headers(post).get("Content-Type")).toBe("application/json");
    expect(headers(post).get("X-Plex-Product")).toBe("Plex Web");
    expect(headers(post).get("X-Plex-Token")).toBe("account-token");
    expect(headers(post).get("X-Plex-Session-Identifier")).toMatch(/^[0-9a-f-]{36}$/);
    const entry = decodeEnvelope(post?.init?.body).value;
    expect(entry.map(({ id, type, hidden }) => ({ id, type, hidden }))).toEqual([
      { id: "experience", type: "json", hidden: true },
    ]);

    // Pinning twice keeps one pin in place.
    await run(SidebarPins.toggle(live, "account-token", anime, "pin"));
    const unpinned = Result.getOrThrow(
      await run(SidebarPins.toggle(live, "account-token", { ...anime, title: "Renamed" }, "unpin")),
    );
    expect(unpinned.map((p) => p.title)).toEqual(["Movies"]);
    expect(plex.stored()).toEqual(original);
  });

  test("a first pin creates the sidebar settings and marks setup complete", async () => {
    const plex = account({ recentSearches: unknownKeys.recentSearches });
    const movies = SidebarPins.forSection(
      server,
      { key: "1", type: "movie", title: "Movies" },
      true,
    );
    await run(SidebarPins.toggle(live, "t", movies, "pin"));
    expect(plex.stored()).toEqual({
      recentSearches: unknownKeys.recentSearches,
      sidebarSettings: { hasCompletedSetup: true, pinnedSources: [movies] },
    });
    expect(movies).toMatchObject({
      key: `source--movies--${machine}--com.plexapp.plugins.library--1`,
      sourceType: "movies",
      serverFriendlyName: "Augie's Haus",
    });
  });

  test(
    "an unreadable experience setting is never overwritten",
    refusesToWrite({ settings: [{ id: "experience", type: "json", value: "[1]" }] }),
  );
  test(
    "an experience entry without a value is never overwritten",
    refusesToWrite({ settings: [{ id: "experience", type: "json" }] }),
  );
  test(
    "a user body without settings is never overwritten",
    refusesToWrite({ id: 1, username: "augie" }),
  );

  test("pins match library sections by machine, provider and directory", () => {
    const anime = SidebarPins.forSection(server, { key: "4", type: "show", title: "Anime" }, true);
    expect(SidebarPins.isSection(anime, machine, "4")).toBe(true);
    expect(SidebarPins.isSection(anime, machine, "2")).toBe(false);
    expect(SidebarPins.isSection(anime, "cabin", "4")).toBe(false);
    expect(
      SidebarPins.isSection({ ...anime, providerIdentifier: "tv.plex.provider.vod" }, machine, "4"),
    ).toBe(false);
  });
});
