import { expect, spyOn, test } from "bun:test";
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

test("allServers returns every verified server, owned first, skipping unreachable and spoofed ones", async () => {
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
  const servers = Result.getOrThrow(await run(Discovery.allServers(ctx, "account-token")));
  spy.mockRestore();
  expect(servers.map((s) => [s.name, s.accessToken])).toEqual([
    ["Augie's Haus", "haus-token"],
    ["Jon", "jon-token"],
    ["TWONG Media", "twong-token"],
  ]);
});

test("allServers fails with every attempt when nothing verifies", async () => {
  const spy = stubPlex([resource("A", "a", true), resource("B", "b", false)], {});
  const result = await run(Discovery.allServers(ctx, "account-token"));
  spy.mockRestore();
  if (Result.isSuccess(result)) throw new Error("expected failure");
  expect(result.failure).toBeInstanceOf(ServerUnreachable);
  if (result.failure instanceof ServerUnreachable) expect(result.failure.attempts).toHaveLength(2);
});

test("allServers reports an account with no servers", async () => {
  const spy = stubPlex([], {});
  const result = await run(Discovery.allServers(ctx, "account-token"));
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
  const servers = Result.getOrThrow(await run(Discovery.allServers(ctx, "account-token")));
  spy.mockRestore();
  expect(servers).toHaveLength(1);
  expect(seenTokens).toEqual(["haus-token"]);
});
