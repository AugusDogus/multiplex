import { describe, expect, spyOn, test } from "bun:test";
import { Effect, Result } from "effect";
import { Auth } from "./auth";
import { ClientIdentity, Endpoints } from "./config";
import { candidates, Discovery, type Resource, type VerifiedServer } from "./discovery";
import { PlaybackUnsupported, UnsafeServerPath } from "./errors";
import { Library, type MediaItem } from "./library";
import { planPlayback } from "./playback";
import { ServerPath } from "./serverPath";
import { Frames } from "./syncplay/frames";
import { Together } from "./together";

const ctx = { endpoints: Endpoints.live(), identity: ClientIdentity.make("hardening-test") };
const server: VerifiedServer = {
  name: "Home",
  machineIdentifier: "abc",
  uri: "https://10-0-0-2.abc.plex.direct:32400",
  accessToken: "server-token",
  local: true,
  relay: false,
};

describe("ServerPath", () => {
  test.each(["https://evil.example/x", "//evil.example/x", "/\\evil.example", "library/parts/1"])(
    "refuses %p",
    (path) => expect(Result.isFailure(ServerPath.resolve(server.uri, path))).toBe(true),
  );

  test("keeps query-bearing part keys on the verified origin", () => {
    const url = Result.getOrThrow(
      ServerPath.resolve(server.uri, "/library/parts/1/file.m3u8?session=x"),
    );
    expect(url.origin).toBe(server.uri);
    expect(url.searchParams.get("session")).toBe("x");
  });

  test("library requests with absolute keys fail before any token is sent", async () => {
    const fetchSpy = spyOn(globalThis, "fetch");
    const result = await Effect.runPromise(
      Effect.result(Library.item(ctx, server, "https://evil.example/library/metadata/1")),
    );
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(UnsafeServerPath);
    expect(fetchSpy).not.toHaveBeenCalled();
    fetchSpy.mockRestore();
  });

  test("playback refuses a part key that points off-origin", async () => {
    const item: MediaItem = {
      ratingKey: "9",
      key: "/library/metadata/9",
      type: "movie",
      title: "Film",
      Media: [{ container: "m3u8", Part: [{ key: "//evil.example/x.m3u8", container: "m3u8" }] }],
    };
    const env = {
      decodingInfo: () => Promise.resolve({ supported: true, smooth: true }),
      canPlayNativeHls: false,
      mseSupported: true,
      hdrScreen: true,
    };
    const result = await Effect.runPromise(
      Effect.result(
        planPlayback(ctx, server, item, env, {
          offsetSeconds: 0,
          viewport: { width: 1, height: 1 },
        }),
      ),
    );
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(PlaybackUnsupported);
  });
});

const connection = (uri: string, protocol: string) => ({
  protocol,
  address: "10.0.0.2",
  port: 32400,
  uri,
  local: true,
  relay: false,
});

const resource = (clientIdentifier: string, uri: string): Resource => ({
  name: clientIdentifier,
  product: "Plex Media Server",
  provides: "server",
  clientIdentifier,
  connections: [connection(uri, "https")],
});

describe("discovery", () => {
  test("trusts the parsed URI scheme, not the advertised protocol field", () => {
    expect(candidates(resource("abc", "http://10.0.0.2:32400"), Endpoints.live())).toEqual([
      {
        kind: "Refused",
        uri: "http://10.0.0.2:32400",
        outcome: "refused: plain HTTP is only allowed against the local emulator",
      },
    ]);
  });

  test("falls through to the next server when the first is offline", async () => {
    const offline = "https://offline.plex.direct:32400";
    const online = "https://online.plex.direct:32400";
    const fake = (input: URL | RequestInfo) => {
      const url = new URL(input instanceof Request ? input.url : String(input));
      if (url.pathname === "/api/v2/resources")
        return Promise.resolve(
          Response.json([resource("first", offline), resource("second", online)]),
        );
      if (url.origin === online && url.pathname === "/identity")
        return Promise.resolve(Response.json({ MediaContainer: { machineIdentifier: "second" } }));
      return Promise.reject(new TypeError("connection refused"));
    };
    const fetchSpy = spyOn(globalThis, "fetch").mockImplementation(
      Object.assign(fake, { preconnect: fetch.preconnect }),
    );
    const verified = await Effect.runPromise(Discovery.firstServer(ctx, "account-token"));
    expect(verified).toMatchObject({ machineIdentifier: "second", uri: online });
    const identityCalls = fetchSpy.mock.calls.filter(([input]) =>
      String(input).endsWith("/identity"),
    );
    expect(identityCalls).toHaveLength(2);
    fetchSpy.mockRestore();
  });
});

describe("Watch Together wire format", () => {
  test("source URIs carry the library provider and parse back to a server-relative key", () => {
    const uri = Together.sourceUri("abc", "/library/metadata/9");
    expect(uri).toBe("server://abc/com.plexapp.plugins.library/library/metadata/9");
    expect(Together.parseSourceUri(uri)).toEqual({
      machineIdentifier: "abc",
      key: "/library/metadata/9",
    });
    expect(Together.parseSourceUri("server://abc//evil.example/x")).toBeUndefined();
  });

  test("the room's advertised SyncPlay host and port are honored", () => {
    const room = {
      id: "r",
      title: "t",
      users: [],
      syncplayHost: "sp2.plex.tv",
      syncplayPort: 8443,
    };
    expect(Together.syncplayUrl(ctx, room)).toEqual(Result.succeed("wss://sp2.plex.tv:8443/ws"));
    expect(
      Together.syncplayUrl(ctx, {
        ...room,
        syncplayHost: "pop-atl00.syncplay.plex.services",
        syncplayPort: 7776,
      }),
    ).toEqual(Result.succeed("wss://pop-atl00.syncplay.plex.services:7776/ws"));
  });

  test.each([
    "evil.example",
    "plex.tv.evil.example",
    "syncplay.plex.services.evil.example",
    "evilsyncplay.plex.services",
    "evilplex.tv",
    "sp.plex.tv/x",
    "a b.plex.tv",
  ])("live SyncPlay refuses advertised host %p", (syncplayHost) => {
    const result = Together.syncplayUrl(ctx, { id: "r", title: "t", users: [], syncplayHost });
    expect(Result.isFailure(result) && result.failure.reason).toBe("UnsafeEndpoint");
  });

  test("emulator SyncPlay must stay on the configured emulator origin", () => {
    const emu = { ...ctx, endpoints: Endpoints.emulator("http://127.0.0.1:32401") };
    const room = { id: "r", title: "t", users: [], syncplayHost: "127.0.0.1", syncplayPort: 32401 };
    expect(Together.syncplayUrl(emu, room)).toEqual(Result.succeed("ws://127.0.0.1:32401/ws"));
    expect(Result.isFailure(Together.syncplayUrl(emu, { ...room, syncplayPort: 9 }))).toBe(true);
    expect(
      Result.isFailure(Together.syncplayUrl(emu, { ...room, syncplayHost: "sp.plex.tv" })),
    ).toBe(true);
  });

  test("live counter-only State frames decode without a commandId", () => {
    const frame = Frames.decode(
      JSON.stringify({
        State: {
          playstate: { paused: false, position: 12.5, setBy: "bob" },
          ignoringOnTheFly: { server: 1 },
          ping: { latencyCalculation: 1 },
        },
      }),
    );
    expect(Result.isSuccess(frame)).toBe(true);
  });
});

describe("Plex Web OAuth URL", () => {
  test.each([
    [true, "https://clients.plex.tv/api/v2/pins?strong=true"],
    [false, "https://plex.tv/api/v2/pins?strong=false"],
  ])("makes a PIN (strong: %p) where it is looked up later", async (strong, expected) => {
    const fetched = spyOn(globalThis, "fetch").mockResolvedValue(
      Response.json({ id: 1, code: "code", authToken: null }, { status: 201 }),
    );
    try {
      const pin = await Effect.runPromise(Auth.createPin(ctx, { strong }));
      expect(pin.code).toBe("code");
      expect(String(fetched.mock.calls[0]?.[0])).toBe(expected);
    } finally {
      fetched.mockRestore();
    }
  });

  test("builds the official app.plex.tv/auth#? URL with clientID, strong code, and optional forwardUrl", () => {
    const url = Auth.oauthUrl(ctx, { code: "strong-secret-code" }, "https://multiplex.gg/");
    expect(url.startsWith("https://app.plex.tv/auth#?")).toBe(true);
    const params = new URLSearchParams(url.slice("https://app.plex.tv/auth#?".length));
    expect(params.get("clientID")).toBe("hardening-test");
    expect(params.get("code")).toBe("strong-secret-code");
    expect(params.get("context[device][product]")).toBe("Multiplex");
    expect(params.get("forwardUrl")).toBe("https://multiplex.gg/");
  });
});
