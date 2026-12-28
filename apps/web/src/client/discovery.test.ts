import { describe, expect, spyOn, test } from "bun:test";
import { Effect, Result } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import { Discovery, type Resource } from "./discovery";
import { NoServerFound, ServerUnreachable } from "./errors";

const ctx = { endpoints: Endpoints.live(), identity: ClientIdentity.make("discovery-test") };

const resource = (name: string, id: string, owned: boolean): Resource => ({
  name,
  product: "Plex Media Server",
  provides: "server",
  clientIdentifier: id,
  owned,
  accessToken: `${id}-token`,
  connections: [
    {
      protocol: "https",
      address: "10.0.0.2",
      port: 32400,
      uri: `https://${id}.plex.direct:32400`,
      local: false,
      relay: false,
    },
  ],
});

/** plex.tv lists `resources`; each server's `/identity` answers per `identities` (or is down). */
function stubPlex(resources: readonly Resource[], identities: Record<string, string>) {
  const fake = (input: RequestInfo | URL) => {
    const url = new URL(input instanceof Request ? input.url : String(input));
    if (url.pathname === "/api/v2/resources") return Promise.resolve(Response.json(resources));
    const id = url.hostname.split(".")[0] ?? "";
    const answer = identities[id];
    return answer === undefined
      ? Promise.reject(new TypeError("connection refused"))
      : Promise.resolve(Response.json({ MediaContainer: { machineIdentifier: answer } }));
  };
  return spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
}

const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(Effect.result(effect));

const allServers = Discovery.open(ctx, "account-token").pipe(
  Effect.flatMap(({ servers }) => servers),
);

test("opening an account lists every verified server, owned first, skipping unreachable and spoofed ones", async () => {
  const spy = stubPlex(
    [
      resource("Jon", "jon", false),
      resource("Augie's Haus", "haus", true),
      resource("Offline", "offline", true),
      resource("TWONG Media", "twong", false),
      resource("Impostor", "impostor", false),
    ],
    { jon: "jon", haus: "haus", twong: "twong", impostor: "someone-else" },
  );
  const servers = Result.getOrThrow(await run(allServers));
  spy.mockRestore();
  expect(servers.map((s) => [s.name, s.accessToken])).toEqual([
    ["Augie's Haus", "haus-token"],
    ["Jon", "jon-token"],
    ["TWONG Media", "twong-token"],
  ]);
});

test("opening an account names every server when nothing verifies", async () => {
  const spy = stubPlex([resource("A", "a", true), resource("B", "b", false)], {});
  const result = await run(allServers);
  spy.mockRestore();
  if (Result.isSuccess(result)) throw new Error("expected failure");
  expect(result.failure).toBeInstanceOf(ServerUnreachable);
  if (result.failure instanceof ServerUnreachable)
    expect(result.failure).toMatchObject({
      name: "A",
      servers: [
        { name: "A", reachable: false },
        { name: "B", reachable: false },
      ],
    });
});

test("opening an account reports an account with no servers", async () => {
  const spy = stubPlex([], {});
  const result = await run(allServers);
  spy.mockRestore();
  expect(Result.isFailure(result) && result.failure).toBeInstanceOf(NoServerFound);
});

test("verify sends the server token on /identity so PMS reflects non-localhost CORS origins", async () => {
  const seenTokens: (string | null)[] = [];
  const fake = (input: RequestInfo | URL, init?: RequestInit) => {
    const url = new URL(input instanceof Request ? input.url : String(input));
    if (url.pathname === "/api/v2/resources")
      return Promise.resolve(Response.json([resource("Augie's Haus", "haus", true)]));
    const headers = new Headers(init?.headers);
    seenTokens.push(headers.get("X-Plex-Token"));
    return Promise.resolve(Response.json({ MediaContainer: { machineIdentifier: "haus" } }));
  };
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
  const servers = Result.getOrThrow(await run(allServers));
  spy.mockRestore();
  expect(servers).toHaveLength(1);
  expect(seenTokens).toEqual(["haus-token"]);
});

describe("choosing a connection", () => {
  type Address = "lan" | "wan" | "relay";
  const connection = (address: Address) => ({
    protocol: "https",
    address: "10.0.0.2",
    port: 32400,
    uri: `https://${address}.plex.direct:32400`,
    local: address === "lan",
    relay: address === "relay",
  });

  /** Connects to a server whose addresses answer after `delays` ms, or never. */
  async function connect(delays: Partial<Record<Address, number | "never">>) {
    const cancelled: string[] = [];
    const fake = async (input: RequestInfo | URL, init?: RequestInit) => {
      const { hostname } = new URL(input instanceof Request ? input.url : String(input));
      const [, delay] =
        Object.entries(delays).find(([address]) => hostname.startsWith(`${address}.`)) ?? [];
      await new Promise<void>((resolve, reject) => {
        if (typeof delay === "number") setTimeout(resolve, delay);
        init?.signal?.addEventListener("abort", () => {
          cancelled.push(hostname);
          reject(new DOMException("aborted", "AbortError"));
        });
      });
      return Response.json({ MediaContainer: { machineIdentifier: "haus" } });
    };
    const spy = spyOn(globalThis, "fetch").mockImplementation(
      Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
    );
    const advertised = (["relay", "wan", "lan"] as const).filter((a) => delays[a] !== undefined);
    const started = performance.now();
    const server = Result.getOrThrow(
      await run(
        Discovery.connect(
          ctx,
          { ...resource("Haus", "haus", true), connections: advertised.map(connection) },
          "account-token",
        ),
      ),
    );
    const elapsedMs = performance.now() - started;
    spy.mockRestore();
    return { chosen: new URL(server.uri).hostname, elapsedMs, cancelled };
  }

  test("an address that never answers does not hold up one that did", async () => {
    const { chosen, elapsedMs, cancelled } = await connect({ lan: "never", wan: 10 });
    expect(chosen).toBe("wan.plex.direct");
    expect(elapsedMs).toBeLessThan(1000);
    expect(cancelled).toEqual(["lan.plex.direct"]);
  });

  test("the best address wins at once, whatever is still pending below it", async () => {
    const { chosen, elapsedMs } = await connect({ lan: 10, wan: "never", relay: "never" });
    expect(chosen).toBe("lan.plex.direct");
    expect(elapsedMs).toBeLessThan(250);
  });

  test("a better address that answers a little later still wins", async () => {
    expect((await connect({ lan: 120, wan: 5 })).chosen).toBe("lan.plex.direct");
  });

  test("addresses failing one after another do not extend the wait", async () => {
    const lan = ["a", "b", "c", "d", "e"];
    const fake = async (input: RequestInfo | URL) => {
      const { hostname } = new URL(input instanceof Request ? input.url : String(input));
      const index = lan.indexOf(hostname.split(".")[0] ?? "");
      await Bun.sleep(index === -1 ? 5 : 200 * (index + 1));
      if (index !== -1) throw new TypeError("connection refused");
      return Response.json({ MediaContainer: { machineIdentifier: "haus" } });
    };
    const spy = spyOn(globalThis, "fetch").mockImplementation(
      Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
    );
    const connections = [
      connection("wan"),
      ...lan.map((name) => ({ ...connection("lan"), uri: `https://${name}.plex.direct:32400` })),
    ];
    const started = performance.now();
    await run(
      Discovery.connect(ctx, { ...resource("Haus", "haus", true), connections }, "account-token"),
    );
    spy.mockRestore();
    expect(performance.now() - started).toBeLessThan(700);
  });

  test("a relay waits for a direct address however long it takes", async () => {
    expect((await connect({ wan: 700, relay: 5 })).chosen).toBe("wan.plex.direct");
  });
});

/** `slow` never answers; every other server does at once. */
function stubServers(resources: readonly Resource[], slow: string) {
  const fake = (input: RequestInfo | URL, init?: RequestInit) => {
    const url = new URL(input instanceof Request ? input.url : String(input));
    if (url.pathname === "/api/v2/resources") return Promise.resolve(Response.json(resources));
    const id = url.hostname.split(".")[0] ?? "";
    if (id !== slow)
      return Promise.resolve(Response.json({ MediaContainer: { machineIdentifier: id } }));
    return new Promise<Response>((_, reject) => {
      init?.signal?.addEventListener("abort", () => reject(new Error("timed out")));
    });
  };
  return spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
}

describe("opening an account", () => {
  const haus = resource("Haus", "haus", true);
  const cabin = resource("Cabin", "cabin", false);
  const offline = resource("Offline", "offline", false);

  test("an offline server holds up the list of servers, not the one being opened", async () => {
    const spy = stubServers([haus, offline, cabin], "offline");
    const started = performance.now();
    const { server, servers } = await Effect.runPromise(Discovery.open(ctx, "account-token"));
    expect(server.name).toBe("Haus");
    expect(performance.now() - started).toBeLessThan(1000);
    expect((await Effect.runPromise(servers)).map((s) => s.name)).toEqual(["Haus", "Cabin"]);
    spy.mockRestore();
  });

  test("the preferred server opens, and one that has left the account gives way", async () => {
    const spy = stubServers([haus, cabin, offline], "offline");
    const [preferred, gone] = await Promise.all(
      ["cabin", "gone"].map((id) =>
        Effect.runPromise(Discovery.open(ctx, "account-token", { preferred: id })),
      ),
    );
    spy.mockRestore();
    expect(preferred?.server.name).toBe("Cabin");
    expect(gone?.server.name).toBe("Haus");
  });

  test("a link to a server the account does not have falls back to the one used last", async () => {
    const spy = stubServers([haus, cabin], "offline");
    const [linked, fallback] = await Promise.all(
      ["haus", "a-stranger's"].map((preferred) =>
        Effect.runPromise(Discovery.open(ctx, "account-token", { preferred, otherwise: "cabin" })),
      ),
    );
    spy.mockRestore();
    expect(linked?.server.name).toBe("Haus");
    expect(fallback?.server.name).toBe("Cabin");
  });

  test("an offline preferred server is not swapped for another, which is only offered", async () => {
    const spy = stubServers([haus, cabin, offline], "offline");
    const result = await run(
      Discovery.open(ctx, "account-token", { preferred: "offline", identityTimeoutMs: 100 }),
    );
    spy.mockRestore();
    expect(Result.isFailure(result) && result.failure).toMatchObject({
      name: "Offline",
      answered: false,
      servers: [
        { machineIdentifier: "haus", name: "Haus", reachable: true },
        { machineIdentifier: "cabin", name: "Cabin", reachable: true },
        { machineIdentifier: "offline", name: "Offline", reachable: false },
      ],
    });
  });
});
