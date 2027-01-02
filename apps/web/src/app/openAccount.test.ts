import { afterEach, beforeEach, expect, test } from "bun:test";
import { Effect } from "effect";
import type { WebClient } from "../client/index";
import { openAccount } from "./openAccount";
import { Route } from "./router";
import { testServers } from "./testServers";

let servers: Awaited<ReturnType<typeof testServers>>;
let plex: typeof servers.plex;
let haus: typeof servers.haus;
let cabin: typeof servers.cabin;
let client: WebClient;
let token: string;

beforeEach(async () => {
  servers = await testServers();
  ({ plex, haus, cabin, client, token } = servers);
});
afterEach(() => servers.stop());

const both = { preferred: "multiplex-local-pms" };
const haveServers = (hausUp: boolean, cabinUp: boolean) => [
  { machineIdentifier: "multiplex-local-pms", name: "Haus", reachable: hausUp },
  { machineIdentifier: "cabin", name: "Cabin", reachable: cabinUp },
];

test("a server that is off keeps the sign-in, and one that answers is only offered", async () => {
  haus.stop();
  expect(await openAccount(client, token, both)).toEqual({
    kind: "Failed",
    failure: {
      why: "Server",
      server: { machineIdentifier: "multiplex-local-pms", name: "Haus" },
      servers: haveServers(false, true),
    },
  });
  // Asked for, it opens.
  expect(await openAccount(client, token, { preferred: "cabin" })).toMatchObject({
    kind: "Opened",
    value: { ready: { catalog: { server: { name: "Cabin" } } } },
  });
});

/** The server and title a link opens for this account, which used Haus last. */
const titleAt = async (link: string) => {
  const route = Route.parse(`https://multiplex.gg${link}`);
  const opened = await openAccount(client, token, {
    preferred: Route.server(route),
    otherwise: "multiplex-local-pms",
  });
  if (opened.kind !== "Opened" || route?.kind !== "Item") return undefined;
  const { server } = opened.value.ready.catalog;
  const { title } = await Effect.runPromise(client.details(server, route.ratingKey));
  return [server.name, title];
};

test("a link opens its title on the server it names, not the same number on the last one", async () => {
  expect(await titleAt("/item/102?server=cabin")).toEqual(["Cabin", "Low Tide"]);
  expect(await titleAt("/item/102?server=multiplex-local-pms")).toEqual(["Haus", "Afterglow"]);
  // An old link means the server used last, as before.
  expect(await titleAt("/item/102")).toEqual(["Haus", "Afterglow"]);
});

test("a server that answers with an error keeps the sign-in, and opens once it is up", async () => {
  haus.mode = 503;
  cabin.mode = 500;
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Failed",
    failure: { why: "ServerError", server: { name: "Haus" }, servers: haveServers(false, false) },
  });
  haus.mode = "Up";
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Opened",
    value: { ready: { catalog: { server: { name: "Haus" } } } },
  });
});

test("only a 401 from plex.tv gives the sign-in up", async () => {
  plex.mode = 401;
  expect(await openAccount(client, token, both)).toMatchObject({ kind: "Rejected" });
  // Whatever the server says of it.
  haus.knows = () => false;
  expect(await openAccount(client, token, both)).toMatchObject({ kind: "Rejected" });
  plex.mode = 403;
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Failed",
    failure: { why: "PlexError" },
  });
});

test("a server that refuses its access token opens with the new one that plex.tv has", async () => {
  servers.account.accessToken = (asked) => (asked === 0 ? "old" : "new");
  haus.knows = (access) => access === "new";
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Opened",
    value: { ready: { catalog: { server: { name: "Haus", accessToken: "new" } } } },
  });
});

test("a server that goes on refusing keeps the sign-in, and says so", async () => {
  haus.knows = () => false;
  expect(await openAccount(client, token, both)).toEqual({
    kind: "Failed",
    failure: {
      why: "Refused",
      server: { machineIdentifier: "multiplex-local-pms", name: "Haus" },
      servers: haveServers(false, true),
    },
  });
});

test("a server that refuses while plex.tv does not answer is plex.tv's to explain", async () => {
  haus.knows = () => {
    // It answered once, with where the server is.
    plex.mode = 502;
    return false;
  };
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Failed",
    failure: { why: "PlexError" },
  });
});

test("a 401 from whatever sits at the server's address is not the server's", async () => {
  haus.mode = 401;
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Failed",
    failure: { why: "ServerError", server: { name: "Haus" } },
  });
});

test("plex.tv answering with an error, or not at all, keeps the sign-in", async () => {
  plex.mode = 502;
  expect(await openAccount(client, token, both)).toMatchObject({ failure: { why: "PlexError" } });
  plex.stop();
  expect(await openAccount(client, token, both)).toMatchObject({ failure: { why: "Plex" } });
});

test("a slow server gets longer to answer each time", async () => {
  haus.delayMs = 2_700;
  const [first, second] = await Promise.all([
    openAccount(client, token, { ...both, tries: 0 }),
    openAccount(client, token, { ...both, tries: 1 }),
  ]);
  expect(first).toMatchObject({ kind: "Failed", failure: { why: "Server" } });
  expect(second).toMatchObject({ kind: "Opened" });
}, 15_000);

/** The libraries that the app opens with, and the newest titles of each. */
const openedLibraries = async () => {
  const opened = await openAccount(client, token, both);
  if (opened.kind !== "Opened") throw new Error(`it did not open: ${JSON.stringify(opened)}`);
  return opened.value.ready.catalog.libraries.map(({ items }) =>
    items.map(({ title, year }) => ({ title, year })),
  );
};

test("a film with an odd detail among a library's newest does not keep the app from opening", async () => {
  const [films = [], ...others] = await openedLibraries();
  const year = films[0]?.year;
  expect(year).toBeNumber();
  haus.rewrite = (path, body) =>
    path === "/library/sections/1/all" ? body.replace(`"year":${year}`, '"year":{"odd":1}') : body;
  const [oddFilms = [], ...same] = await openedLibraries();
  expect(same).toEqual(others);
  expect(oddFilms.map(({ title }) => title)).toEqual(films.map(({ title }) => title));
  expect(oddFilms.filter((film) => film.year === undefined)).toHaveLength(1);
});

test("Home is there before the guide and the newest titles of every library", async () => {
  const late = new Set(["/library/sections/1/all", "/livetv/dvrs"]);
  let isHeld = true;
  const hold = (path: string) => isHeld && late.has(path);
  const asked: string[] = [];
  const answer = globalThis.fetch;
  // The server itself keeps those two back until Home has been shown.
  const holding = Object.assign(
    async (...args: Parameters<typeof answer>) => {
      const [to] = args;
      const { pathname } = new URL(to instanceof Request ? to.url : String(to));
      asked.push(pathname);
      while (hold(pathname)) await Bun.sleep(5);
      return answer(...args);
    },
    { preconnect: answer.preconnect },
  );
  globalThis.fetch = holding;
  try {
    const shown: { rows: number; partial: boolean | undefined; rooms: boolean }[] = [];
    const opened = await openAccount(client, token, {
      ...both,
      onHome: ({ catalog }) => {
        shown.push({
          rows: catalog.hubs.length,
          partial: catalog.partial,
          rooms: catalog.rooms !== undefined,
        });
        isHeld = false;
      },
    });
    expect(shown).toHaveLength(1);
    expect(shown[0]?.rows).toBeGreaterThan(0);
    expect(shown[0]).toMatchObject({ partial: true, rooms: true });
    expect(opened).toMatchObject({ kind: "Opened" });
    if (opened.kind !== "Opened") return;
    const { catalog } = opened.value.ready;
    expect(catalog.partial).toBeUndefined();
    expect(catalog.channels.length).toBeGreaterThan(0);
    // The watchlist has a page of its own, and nothing waits for it.
    expect(asked.some((path) => path.includes("watchlist"))).toBe(false);
  } finally {
    globalThis.fetch = answer;
  }
});
