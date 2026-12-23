import { startEmulator } from "@multiplex/emulate";
import { expect, test } from "bun:test";
import { ConfigProvider, Effect, Schema as S } from "effect";
import { TestClock } from "effect/testing";
import { makeCompanion } from "./index";
import { makePreviews } from "./preview";

const key = "test-operator-key".repeat(2);
const scope = { roomId: "film-night", serverId: "pms-1", ratingKey: "123", guestLabel: "Guest" };
const app = (env: Record<string, string> = {}) =>
  makeCompanion.pipe(
    Effect.provide(
      ConfigProvider.layer(ConfigProvider.fromUnknown({ COMPANION_OPERATOR_KEY: key, ...env })),
    ),
  );
const post = (path: string, body: unknown, token = key) =>
  new Request("https://untrusted.example" + path, {
    method: "POST",
    headers: { authorization: "Bearer " + token, "content-type": "application/json" },
    body: JSON.stringify(body),
  });
const get = (path: string) => new Request("https://untrusted.example" + path);
const issued = S.decodeUnknownSync(S.Struct({ ticket: S.String, expiresAt: S.Int }));

test("registration escapes every field and handoff links ignore the request host", async () => {
  const { fetch } = await Effect.runPromise(app());
  const attack = `"><script>alert('x')&</script>`;
  const response = await fetch(
    post("/api/rooms/preview", {
      roomId: scope.roomId,
      title: "Title" + attack,
      hostName: "Host" + attack,
      roomName: "Room" + attack,
    }),
  );
  expect(response.status).toBe(200);
  const page = await fetch(get("/r/film-night"));
  const html = await page.text();
  for (const name of ["og:title", "og:description", "og:image", "twitter:card"])
    expect(html).toContain(name);
  for (const name of ["Title", "Host", "Room"])
    expect(html).toContain(name + Bun.escapeHTML(attack));
  expect(html).not.toContain("<script>");
  expect(html).not.toContain("untrusted.example");
  expect(html).toContain('href="multiplex://room/film-night"');
  expect(html).toContain('href="https://app.multiplex.gg/?roomId=film-night"');
  expect(await (await fetch(get("/api/unfurl?roomId=film-night"))).json()).toMatchObject({
    title: "Title" + attack,
  });
  const crawler = get("/api/unfurl?roomId=film-night");
  crawler.headers.set("accept", "text/html");
  expect(await (await fetch(crawler)).text()).toBe(html);
  expect((await fetch(get("/watch-together.png"))).headers.get("content-type")).toBe("image/png");
  expect((await fetch(get("/api/unfurl?roomId=%22%3E"))).status).toBe(400);
});

test("unsafe launch origins prevent startup", async () => {
  const failure = await Effect.runPromise(
    Effect.flip(app({ COMPANION_WEB_ORIGIN: "javascript:alert(1)" })),
  );
  expect(failure.message).toContain("COMPANION_WEB_ORIGIN");
});

test("ticket tampering fails before redemption and concurrent uses share a single budget", async () => {
  const { fetch } = await Effect.runPromise(app());
  const { ticket } = issued(
    await (await fetch(post("/api/guest/tickets", { ...scope, maxUses: 2 }))).json(),
  );
  const verify = (value: string) => fetch(post("/api/guest/verify", { ticket: value }, ""));
  const [payload, mac] = S.decodeUnknownSync(S.Tuple([S.String, S.String]))(ticket.split("."));
  expect(mac).toHaveLength(43);
  const altered = Buffer.from(payload, "base64url")
    .toString()
    .replace("film-night", "another-room");
  expect((await verify(Buffer.from(altered).toString("base64url") + "." + mac)).status).toBe(422);
  const badMac = (mac.startsWith("x") ? "y" : "x") + mac.slice(1);
  expect((await verify(payload + "." + badMac)).status).toBe(422);
  const first = await verify(ticket);
  expect(await first.json()).toMatchObject({ scope: { ...scope, maxUses: 2 }, remainingUses: 1 });
  const results = await Promise.all([verify(ticket), verify(ticket)]);
  expect(results.map((r) => r.status).toSorted()).toEqual([200, 422]);
});

test("default lifetime is 15 minutes and redemption fails at expiry", async () => {
  await Effect.runPromise(
    Effect.gen(function* () {
      const { registry } = yield* app();
      const { ticket, expiresAt } = issued(
        yield* registry.invoke("companion.issueGuestTicket", scope),
      );
      expect(expiresAt).toBe(900000);
      yield* TestClock.adjust("15 minutes");
      const result = yield* Effect.flip(registry.invoke("companion.verifyGuestTicket", { ticket }));
      expect(result.detail).toMatchObject({ _tag: "ExpiredTicket" });
    }).pipe(Effect.provide(TestClock.layer())),
  );
});

test("LAN plans require a precise allowlist even for local destinations", async () => {
  const { fetch } = await Effect.runPromise(
    app({
      COMPANION_LAN_ALLOWLIST: "plex.home,169.254.169.254,[::ffff:a9fe:a9fe],[fd00:ec2::254]",
    }),
  );
  await Promise.all(
    [
      "http://169.254.169.254:32400",
      "http://2852039166:32400",
      "http://[::ffff:169.254.169.254]:32400",
      "http://[fd00:ec2::254]:32400",
      "http://[::1]:32400",
      "http://[fd00::1]:32400",
      "http://other.home:32400",
      "ftp://plex.home:32400",
      "http://plex.home:8000",
      "http://plex.home.attacker:32400",
      "http://user:pass@plex.home:32400",
      "http://plex.home:32400/../",
      "http://plex.home:32400?target=x",
    ].map(async (serverUrl) => {
      const response = await fetch(
        post("/api/lan/stream-plan", { console: "ps2", serverUrl, ratingKey: "42" }),
      );
      expect(response.status, serverUrl).toBe(422);
    }),
  );
});

test("console plans only target the fixed Plex HLS endpoint", async () => {
  const { fetch } = await Effect.runPromise(
    app({ COMPANION_LAN_ALLOWLIST: "[fd00::1],plex.home:32400" }),
  );
  await Promise.all(
    (
      [
        ["gamecube", "240x180", "h264", "software"],
        ["wii", "640x360", "h264", "software"],
        ["ps2", "640x480", "mpeg2video", "ipu"],
        ["xbox", "640x480", "h264", "software"],
      ] as const
    ).map(async ([console, resolution, codec, decoder]) => {
      const response = await fetch(
        post("/api/lan/stream-plan", {
          console,
          serverUrl: "http://[fd00::1]:32400",
          ratingKey: "42",
        }),
      );
      expect(response.status).toBe(200);
      const plan = S.decodeUnknownSync(S.Struct({ playlistUrl: S.String }))(await response.json());
      const url = new URL(plan.playlistUrl);
      expect(url.origin).toBe("http://[fd00::1]:32400");
      expect(url.pathname).toBe("/video/:/transcode/universal/start.m3u8");
      expect(Object.fromEntries(url.searchParams)).toMatchObject({
        path: "/library/metadata/42",
        waitForSegments: "1",
        videoResolution: resolution,
        videoCodec: codec,
        directPlay: "0",
        directStream: "0",
      });
      expect(await (await fetch(get("/api/lan/profile?console=" + console))).json()).toMatchObject({
        videoResolution: resolution,
        videoCodec: codec,
        decoder,
      });
    }),
  );
});

test("operator authorization covers REST and capability routes, including when unconfigured", async () => {
  const { fetch } = await Effect.runPromise(app());
  await Promise.all(
    [
      "/api/rooms/preview",
      "/api/guest/tickets",
      "/capabilities/companion.issueGuestTicket",
      "/capabilities/companion.registerPreview",
    ].map(async (path) => {
      expect((await fetch(post(path, scope, "wrong"))).status).toBe(401);
    }),
  );
  const disabled = await Effect.runPromise(app({ COMPANION_OPERATOR_KEY: "" }));
  expect((await disabled.fetch(post("/api/guest/tickets", scope))).status).toBe(401);
});

test("strict contracts reject token delegation, unsafe scope and out-of-range values", async () => {
  const { fetch } = await Effect.runPromise(app());
  await Promise.all(
    [
      { scope: "all" },
      { plexToken: "secret-value" },
      { ratingKey: "../" },
      { maxUses: 0 },
      { maxUses: 1.5 },
      { ttlSeconds: 14401 },
      { ttlSeconds: 0 },
    ].map(async (extra) => {
      const response = await fetch(post("/api/guest/tickets", { ...scope, ...extra }));
      expect(response.status).toBe(400);
      expect(await response.text()).not.toContain("secret-value");
    }),
  );
});

test("all five capabilities project to HTTP and OpenAPI", async () => {
  const { fetch } = await Effect.runPromise(app());
  const doc = S.decodeUnknownSync(
    S.Struct({ openapi: S.String, paths: S.Record(S.String, S.Json) }),
  )(await (await fetch(get("/openapi.json"))).json());
  expect(doc.openapi).toBe("3.1.0");
  expect(Object.keys(doc.paths).toSorted()).toEqual(
    ["health", "issueGuestTicket", "planConsoleStream", "registerPreview", "verifyGuestTicket"].map(
      (name) => "/capabilities/companion." + name,
    ),
  );
  expect(await (await fetch(post("/capabilities/companion.health", {}))).json()).toEqual({
    ok: true,
  });
  const { ticket } = issued(
    await (
      await fetch(post("/capabilities/companion.issueGuestTicket", { ...scope, ttlSeconds: 14400 }))
    ).json(),
  );
  expect((await fetch(post("/api/guest/verify", { ticket }))).status).toBe(200);
  expect((await fetch(post("/capabilities/companion.verifyGuestTicket", { ticket }))).status).toBe(
    422,
  );
});

test("expired or evicted previews fall back to a generic card", async () => {
  await Effect.runPromise(
    Effect.gen(function* () {
      const { capability, unfurl } = yield* makePreviews(
        "https://invite.example",
        "https://web.example",
      );
      const register = (roomId: string) =>
        capability.invoke({
          roomId,
          title: "Private title",
          hostName: "Alex",
          roomName: "Friends",
        });
      expect(yield* register("first")).toEqual({ url: "https://invite.example/r/first" });
      for (let i = 0; i < 1024; i++) yield* register(String(i));
      expect((yield* unfurl("first")).title).toBe("Watch Together on Multiplex");
      expect((yield* unfurl("1023")).title).toBe("Private title");
      yield* TestClock.adjust("10 minutes");
      expect((yield* unfurl("1023")).title).toBe("Watch Together on Multiplex");
    }).pipe(Effect.provide(TestClock.layer())),
  );
});

test("restarts and cache pressure cannot restore a partially spent ticket", async () => {
  const { registry } = await Effect.runPromise(app());
  const issue = registry.invoke("companion.issueGuestTicket", { ...scope, maxUses: 2 });
  const { ticket } = issued(await Effect.runPromise(issue));
  const redeem = registry.invoke("companion.verifyGuestTicket", { ticket });
  await Effect.runPromise(redeem);
  const restarted = await Effect.runPromise(app());
  const rejected = await Effect.runPromise(
    Effect.flip(restarted.registry.invoke("companion.verifyGuestTicket", { ticket })),
  );
  expect(rejected.detail).toMatchObject({ _tag: "InvalidTicket" });
  await Effect.runPromise(
    Effect.forEach(Array.from({ length: 4096 }), () => issue, { discard: true }),
  );
  expect((await Effect.runPromise(Effect.flip(redeem))).detail).toMatchObject({
    _tag: "SpentTicket",
  });
});

test("a client can open the planned playlist directly on an allowlisted Plex emulator", async () => {
  const server = startEmulator(0);
  try {
    const companion = await Effect.runPromise(app({ COMPANION_LAN_ALLOWLIST: server.url.host }));
    const response = await companion.fetch(
      post("/api/lan/stream-plan", {
        console: "ps2",
        serverUrl: server.url.origin,
        ratingKey: "42",
      }),
    );
    const plan = S.decodeUnknownSync(S.Struct({ playlistUrl: S.String }))(await response.json());
    expect(new URL(plan.playlistUrl).origin).toBe(server.url.origin);
    const playlist = await fetch(plan.playlistUrl);
    expect(playlist.status).toBe(200);
    expect(await playlist.text()).toContain("#EXTM3U");
  } finally {
    await server.stop();
  }
});

test("well-known files associate share paths with the native apps", async () => {
  const fingerprint = Array.from({ length: 32 }, (_, i) => i.toString(16).padStart(2, "0")).join(
    ":",
  );
  const { fetch } = await Effect.runPromise(
    app({ APPLE_TEAM_ID: "TEAM123456", ANDROID_SHA256_CERT_FINGERPRINTS: ` ${fingerprint} ,` }),
  );
  const aasa = await fetch(get("/.well-known/apple-app-site-association"));
  expect(aasa.status).toBe(200);
  expect(aasa.headers.get("content-type")).toBe("application/json");
  expect(await aasa.json()).toEqual({
    applinks: {
      details: [
        {
          appIDs: ["TEAM123456.gg.multiplex.app", "TEAM123456.gg.multiplex.ios"],
          components: [{ "/": "/room/*" }, { "/": "/r/*" }, { "/": "/watch/*" }],
        },
      ],
    },
  });
  const links = await fetch(get("/.well-known/assetlinks.json"));
  expect(links.headers.get("content-type")).toBe("application/json");
  expect(await links.json()).toEqual([
    {
      relation: ["delegate_permission/common.handle_all_urls"],
      target: {
        namespace: "android_app",
        package_name: "gg.multiplex.android",
        sha256_cert_fingerprints: [fingerprint.toUpperCase()],
      },
    },
  ]);
  const room = await fetch(get("/r/film-night"));
  expect(room.status).toBe(200);
  const html = await room.text();
  expect(html).toContain('href="multiplex://room/film-night"');
  expect(html).toContain('href="https://app.multiplex.gg/?roomId=film-night"');
  expect((await fetch(get("/watch/%3Cx%3E"))).status).toBe(400);
});

test("well-known defaults use a placeholder team and claim no Android app", async () => {
  const { fetch } = await Effect.runPromise(app());
  expect(await (await fetch(get("/.well-known/apple-app-site-association"))).json()).toMatchObject({
    applinks: {
      details: [{ appIDs: ["ABCDE12345.gg.multiplex.app", "ABCDE12345.gg.multiplex.ios"] }],
    },
  });
  expect(await (await fetch(get("/.well-known/assetlinks.json"))).json()).toEqual([]);
});

test("malformed app identifiers prevent startup", async () => {
  await Promise.all(
    [
      ["APPLE_TEAM_ID", "team/../x"],
      ["ANDROID_SHA256_CERT_FINGERPRINTS", "AB:CD"],
    ].map(async ([name = "", value = ""]) => {
      const failure = await Effect.runPromise(Effect.flip(app({ [name]: value })));
      expect(failure.message).toContain(name);
    }),
  );
});

test.each(["/r/", "/watch/"])(
  "%s renders the dark room page, OG card and native handoff",
  async (prefix) => {
    const { fetch } = await Effect.runPromise(app());
    await fetch(
      post("/api/rooms/preview", {
        roomId: "film-night",
        title: "Heat",
        hostName: "Sam",
        roomName: "Friday",
        participantCount: 3,
      }),
    );
    const room = await fetch(get(prefix + "film-night"));
    expect(room.status).toBe(200);
    expect(room.headers.get("content-type")).toContain("text/html");
    const html = await room.text();
    expect(html).toContain('data-mpx-theme="dark"');
    expect(html).toContain('aria-label="Multiplex"');
    expect(html).toContain('d="M15 6v12a3 3 0 1 0 3-3H6');
    expect(html).toContain('<meta name="theme-color" content="#0a0a0a">');
    expect(html).toContain("Join Sam in Friday on Multiplex. 3 watching.");
    expect(html).toContain('<meta property="og:url" content="https://multiplex.gg/r/film-night">');
    expect(html).toContain(
      '<meta property="og:image" content="https://multiplex.gg/og/film-night.svg">',
    );
    expect(html).toContain('<meta name="twitter:title" content="Heat">');
    expect(html).toContain('<a href="multiplex://room/film-night">Open in Multiplex</a>');
  },
);

test("OpenGraph card escapes every dynamic field as XML", async () => {
  const { fetch } = await Effect.runPromise(app());
  const attack = `<script>&"'</script>\u0000`;
  await fetch(
    post("/api/rooms/preview", {
      roomId: "film-night",
      title: attack,
      hostName: attack,
      roomName: "Room",
      participantCount: 12,
    }),
  );
  const response = await fetch(get("/og/film-night.svg"));
  expect(response.status).toBe(200);
  expect(response.headers.get("content-type")).toBe("image/svg+xml; charset=utf-8");
  const svg = await response.text();
  expect(svg).not.toContain("<script");
  expect(svg).not.toContain("\u0000");
  expect(svg).toContain("&lt;script&gt;&amp;&quot;&#x27;&lt;/script&gt;");
  expect(svg).toContain("Hosted by &lt;script&gt;");
  expect(svg).toContain("12 watching");
  expect(svg).toContain('fill="#0a0a0a"');
  expect(svg).toContain('stroke="#f5f5f5"');
  const generic = await (await fetch(get("/og/unknown-room.svg"))).text();
  expect(generic).toContain("Watch Together on Multiplex");
  expect(generic).not.toContain("watching");
  expect((await fetch(get("/og/%3Cx%3E.svg"))).status).toBe(400);
});
