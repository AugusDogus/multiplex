/** Several machines in front of one emulator, for tests that need more than one server. */
import { startEmulator } from "@multiplex/emulate";
import { Effect, Schema as S } from "effect";
import { ClientIdentity, Endpoints } from "../client/config";
import { createWebClient } from "../client/index";

/** How a server behaves: as it should, or answering each request with this status, or not at all. */
type Mode = "Up" | "Hangs" | number;
type Relay = {
  mode: Mode;
  delayMs: number;
  /** Refuses each request with an access token this one does not know; it says who it is to anybody. */
  knows: (accessToken: string | null) => boolean;
  /** The path that it answers with an error, while it does all else as it should. */
  failsOn: string | undefined;
  /** How often it still does that. */
  failures: number;
  /** Changes what it answers on a path. */
  rewrite: (path: string, body: string) => string;
  /** What it was asked: the method, and the path with its query. */
  readonly asked: string[];
  stop: () => void;
  readonly url: URL;
};

const Resources = S.fromJsonString(S.Array(S.Record(S.String, S.Json)));

/** An account with two servers, which number their titles alike. Only what `cabin` calls them differs. */
export async function testServers(
  options: {
    readonly pinsCabin?: boolean;
    /** Whether the account's Home has a Guest, who has no server. */
    readonly guest?: boolean;
  } = {},
) {
  const emulator = startEmulator(0, { guest: options.guest ?? false });
  let token = "";
  const account = {
    /** The access token of each server that plex.tv hands out, given how often it was asked before. */
    accessToken: (_asked: number): string => "access",
  };

  /** Stands in front of the emulator as one of several machines, each with a will of its own. */
  function relay(
    edit: (path: string, body: string) => string,
    tokens: "Access" | "Account",
  ): Relay {
    const state: Omit<Relay, "stop" | "url"> = {
      asked: [],
      failsOn: undefined,
      failures: Infinity,
      mode: "Up",
      delayMs: 0,
      knows: () => true,
      rewrite: (_, body) => body,
    };
    const server = Bun.serve({
      port: 0,
      hostname: "127.0.0.1",
      async fetch(req): Promise<Response> {
        if (state.mode === "Hangs") await Bun.sleep(2_000);
        if (state.delayMs > 0) await Bun.sleep(state.delayMs);
        if (typeof state.mode === "number") return new Response("no", { status: state.mode });
        const url = new URL(req.url);
        if (req.method !== "OPTIONS")
          state.asked.push(`${req.method} ${url.pathname}${url.search}`);
        if (url.pathname === state.failsOn && state.failures-- > 0)
          return new Response("no", { status: 503 });
        const headers = new Headers(req.headers);
        if (url.pathname !== "/identity" && !state.knows(headers.get("X-Plex-Token")))
          return new Response("no", { status: 401 });
        // The emulator itself only knows the account's token.
        if (tokens === "Access" && headers.has("X-Plex-Token")) headers.set("X-Plex-Token", token);
        headers.delete("host");
        headers.set("accept-encoding", "identity");
        const answer = await fetch(new URL(url.pathname + url.search, emulator.url), {
          method: req.method,
          headers,
          ...(req.body === null ? {} : { body: await req.text() }),
        });
        return new Response(state.rewrite(url.pathname, edit(url.pathname, await answer.text())), {
          status: answer.status,
          headers: { "Content-Type": answer.headers.get("Content-Type") ?? "text/plain" },
        });
      },
    });
    return Object.assign(state, { stop: () => void server.stop(true), url: server.url });
  }

  let asked = 0;
  const haus = relay((_, body) => body, "Access");
  // Another machine with other titles under the same numbers.
  const cabin = relay(
    (_, body) =>
      body.replaceAll("multiplex-local-pms", "cabin").replaceAll("Afterglow", "Low Tide"),
    "Access",
  );
  const plex = relay((path, body) => {
    // A pin of the first library on Cabin, beside the ones the account has.
    if (path === "/api/v2/user" && options.pinsCabin === true)
      return body.replace(
        '\\"pinnedSources\\":[',
        '\\"pinnedSources\\":[{\\"machineIdentifier\\":\\"cabin\\",\\"providerIdentifier\\":\\"com.plexapp.plugins.library\\",\\"directoryID\\":\\"1\\",\\"title\\":\\"Films\\",\\"sourceType\\":\\"movies\\"},',
      );
    if (path !== "/api/v2/resources") return body;
    const [mine] = S.decodeUnknownSync(Resources)(body);
    if (mine === undefined) return body;
    const access = account.accessToken(asked++);
    const at = (name: string, id: string, { port, origin }: URL, owned: boolean) => ({
      ...mine,
      accessToken: access,
      name,
      clientIdentifier: id,
      owned,
      connections: [
        {
          protocol: "http",
          address: "127.0.0.1",
          port: Number(port),
          uri: origin,
          local: true,
          relay: false,
        },
      ],
    });
    return JSON.stringify([
      at("Haus", "multiplex-local-pms", haus.url, true),
      at("Cabin", "cabin", cabin.url, false),
    ]);
  }, "Account");
  const endpoints = Endpoints.emulator(plex.url.origin);
  const client = createWebClient({ endpoints, identity: ClientIdentity.make("servers-test") });
  /** What the viewer does on Plex's page. */
  const approve = (pinId: number) =>
    fetch(new URL(`/emulate/pins/${pinId}/approve`, emulator.url), { method: "POST" });
  const pin = await Effect.runPromise(client.createPin());
  await approve(pin.id);
  token = await Effect.runPromise(client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 2000 }));
  return {
    account,
    approve,
    client,
    token,
    plex,
    haus,
    cabin,
    stop: async () => {
      for (const server of [plex, haus, cabin]) server.stop();
      await emulator.stop();
    },
  };
}
