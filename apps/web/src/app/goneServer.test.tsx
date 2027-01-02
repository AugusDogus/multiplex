/** What the app does while a server is stopped, and once it is back. */
import { expect, test } from "bun:test";
import { Effect } from "effect";
import { Storage } from "./storage";
import { testApp } from "./testApp";
import { UnsentPlaces } from "./unsentPlaces";

const {
  act,
  app,
  servers,
  openHome,
  reload,
  cabinMovies,
  listCabin,
  pause,
  until,
  page,
  click,
  hasButton,
  press,
  go,
} = testApp();

const movies = 'a[href="/library?section=1&server=multiplex-local-pms"]';
const banner = () => document.querySelector("[data-reach]")?.textContent;
const isGone = (name: string) => () => banner()?.includes(`Cannot reach ${name}`) === true;
/** The notice of a page itself that something of it did not load. */
const says = () => [...document.querySelectorAll("[role=alert]")].map((alert) => alert.textContent);

const isHidden = (selector: string) => {
  const element = document.querySelector(`main ${selector}`);
  if (element === null) throw new Error(`There is no ${selector}`);
  return element.closest(".hidden") !== null;
};

test("a library that cannot be read says once that the server is gone, and fills in when it is back", async () => {
  await openHome();
  servers.haus.mode = 503;
  await click(movies);
  await until(isGone("Haus"), "nothing says that Haus is gone");
  expect(banner()).toContain("It may still be starting.");
  expect(banner()).toContain("What is missing here comes as soon as it is back.");
  // That is all of the page, which has nothing else to show, and says nothing of its own.
  expect(isHidden("[aria-busy=true]")).toBe(true);
  expect(says()).toEqual(["Cannot reach Haus"]);
  expect(page()).not.toContain("Could not load");

  servers.haus.mode = "Up";
  await press("Try Again");
  await until(() => banner() === undefined, "the banner does not go");
  await until(() => page().includes("Afterglow"), "the library is not read again");
});

test("without any network the card says just that, once, and can be folded", async () => {
  await openHome();
  servers.haus.mode = 503;
  await act(async () => app.account?.watch.doubt("multiplex-local-pms"));
  await until(isGone("Haus"), "nothing says that Haus is gone");
  const network = async (on: boolean) => {
    Object.defineProperty(navigator, "onLine", { value: on, configurable: true });
    await act(async () => window.dispatchEvent(new Event(on ? "online" : "offline")));
  };
  try {
    await network(false);
    expect(banner()).toBe("You are offlineYou are seeing what was here last time.");
    expect(document.body.textContent).not.toContain("Offline, waiting");
    await click('[data-reach] [aria-label="Show less"]');
    expect(banner()).toBe("You are offline");
    await click('[data-reach] [aria-label="Show more"]');
    expect(banner()).toContain("what was here last time");
  } finally {
    servers.haus.mode = "Up";
    await network(true);
  }
  await until(() => banner() === undefined, "the card does not go");
});

test("what was read before stays under the banner, and is read again by itself", async () => {
  await openHome();
  await click(movies);
  await until(() => page().includes("Afterglow"), "the library is empty");
  servers.haus.mode = 503;
  await act(async () => app.account?.watch.doubt("multiplex-local-pms"));
  await until(isGone("Haus"), "nothing says that Haus is gone");
  expect(banner()).toContain("You are seeing what was here last time.");
  expect(page()).toContain("Afterglow");
  expect(isHidden(".mpx-tile")).toBe(false);
  // It is Home's server, so Home says it too.
  await go("back");
  expect(banner()).toContain("Cannot reach Haus");

  servers.haus.rewrite = (_, body) => body.replaceAll("Afterglow", "New Name");
  servers.haus.mode = "Up";
  // The first try after 3 s, without anybody doing anything.
  await pause(3_200);
  await until(() => banner() === undefined, "the banner does not go");
  await until(() => page().includes("New Name"), "Home is not read again");
}, 10_000);

test("one lost request says nothing and is made up for", async () => {
  await openHome();
  Object.assign(servers.haus, { failsOn: "/hubs/sections/1", failures: 1 });
  await click(movies);
  const said: (string | null)[] = [];
  await until(() => {
    said.push(...says());
    return page().includes("Afterglow");
  }, "the library was not read again");
  expect(said).toEqual([]);
});

test("one thing that always fails is the page's to say, and is not asked for over and over", async () => {
  await openHome();
  servers.haus.failsOn = "/hubs/sections/1";
  await click(movies);
  await until(() => hasButton("Try Again"), "nothing says why");
  expect(page()).toContain("Could not load Movies recommendations.");
  expect(banner()).toBeUndefined();
  await pause(300);
  expect(servers.haus.asked.filter((a) => a.includes("/hubs/sections/1"))).toHaveLength(2);
});

test("a server that was only visited is missed on its own pages, and Home is not touched", async () => {
  await openHome();
  await listCabin();
  servers.cabin.mode = 503;
  await click(cabinMovies);
  await until(isGone("Cabin"), "nothing says that Cabin is gone");
  expect(hasButton("Choose Server")).toBe(false);
  await go("back");
  expect(page()).toContain("Afterglow");
  expect(banner()).toBeUndefined();
  const asked = servers.cabin.asked.length;
  await pause(300);
  expect(servers.cabin.asked).toHaveLength(asked);
  servers.cabin.mode = "Up";
  await go("forward");
  await until(() => page().includes("Low Tide"), "Cabin's library is empty");
  expect(banner()).toBeUndefined();
});

test("a title of the watchlist that cannot be looked for has the banner say why", async () => {
  await openHome();
  await until(() => app.account?.current()?.catalog.watchlist !== undefined, "no watchlist came");
  await act(async () =>
    app.account?.changeAccount(servers.token, (now) => ({
      ...now,
      watchlist: [{ type: "movie", ratingKey: "elsewhere1", title: "Elsewhere" }],
    })),
  );
  await click('a[href="/watchlist"]');
  servers.haus.mode = 503;
  await click('main [aria-label*="Elsewhere"]');
  await until(isGone("Haus"), "nothing says that Haus is gone");
  await until(() => page().includes("can be opened once Haus is back"), "the click did nothing");
  expect(page()).not.toContain("Check your connection");
});

test("a server that answers is not asked anything while nobody does anything", async () => {
  await openHome();
  await click(movies);
  await until(() => page().includes("Afterglow"), "the library is empty");
  await pause(300);
  const asked = [servers.haus, servers.cabin, servers.plex].map((server) => server.asked.length);
  await pause(1_500);
  expect([servers.haus, servers.cabin, servers.plex].map((s) => s.asked.length)).toEqual(asked);
});

test("the page of a title waits for its server after a reload, and opens when it is back", async () => {
  // The viewer's own server, which takes the token of the account.
  servers.account.accessToken = () => servers.token;
  await openHome();
  servers.haus.mode = 503;
  await reload("/item/301?server=multiplex-local-pms");
  await until(isGone("Haus"), "nothing says that Haus is gone");
  await pause(100);
  expect(window.location.pathname).toBe("/item/301");
  expect(says()).toEqual(["Cannot reach Haus"]);
  expect(banner()).toContain("What is missing here comes as soon as it is back.");
  servers.haus.mode = "Up";
  await press("Try Again");
  await until(() => document.querySelector("main h1") !== null, "the title did not open");
  await until(() => banner() === undefined, "the banner does not go");
  expect(window.location.pathname).toBe("/item/301");
});

test("the place in a film that was closed while its server was away gets there afterwards", async () => {
  servers.account.accessToken = () => servers.token;
  const { client } = servers;
  await openHome();
  const haus = app.account?.current()?.catalog.server;
  if (haus === undefined) throw new Error("Haus is not open.");
  const film = await Effect.runPromise(client.details(haus, "101"));
  UnsentPlaces.keep(haus, film, {
    timeMs: 45_000,
    durationMs: film.duration ?? 0,
    watchedAtMs: Date.now(),
    reportedMs: undefined,
  });
  servers.haus.mode = 503;
  await reload("/");
  await until(isGone("Haus"), "nothing says that Haus is gone");
  servers.haus.mode = "Up";
  await press("Try Again");
  await until(() => !UnsentPlaces.has(haus), "the place was not sent");
  expect((await Effect.runPromise(client.details(haus, "101"))).viewOffset).toBe(45_000);
});

test("whom a server is shared with gets the last Home as soon as plex.tv has answered", async () => {
  servers.account.accessToken = () => "of-the-server";
  await openHome();
  await until(() => window.localStorage.getItem("mpx.catalog") !== null, "Home was not kept");
  expect(window.localStorage.getItem("mpx.catalog")).not.toContain("of-the-server");
  servers.haus.mode = 503;
  await reload("/");
  await until(isGone("Haus"), "nothing says that Haus is gone");
  expect(page()).toContain("Afterglow");
  expect(banner()).toContain("You are seeing what was here last time.");
  servers.haus.mode = "Up";
  await press("Try Again");
  await until(() => banner() === undefined, "the banner does not go");
  expect(page()).toContain("Afterglow");
  expect(app.account?.screen).toMatchObject({ kind: "Ready", freshness: "Live" });
});

test("the last Home is the first thing drawn, also of a server with a token of its own", async () => {
  servers.account.accessToken = () => "of-the-server";
  await openHome();
  await until(() => window.localStorage.getItem("mpx.catalog") !== null, "Home was not kept");
  // plex.tv takes its time, and nobody else knows that token.
  servers.plex.delayMs = 400;
  const refused: (string | null)[] = [];
  servers.haus.knows = (token) => {
    if (token !== "of-the-server") refused.push(token);
    return token === "of-the-server";
  };
  await reload("/");
  expect(page()).toContain("Afterglow");
  expect(document.querySelector("main [aria-busy=true]")).toBeNull();
  const before = servers.haus.asked.length;
  // A library that is pressed meanwhile opens, and has its titles once the server has a name.
  await click(movies);
  expect(window.location.pathname).toBe("/library");
  await until(() => page().includes("Recently Added in Movies"), "the library stays empty");
  expect(servers.haus.asked.length).toBeGreaterThan(before);
  await until(() => app.account?.screen.kind === "Ready", "the app did not open");
  expect(refused).toEqual([]);
});

test("signing out leaves no place behind, not even that of the film that closes with it", async () => {
  await openHome();
  await press("Play First Light");
  await until(() => document.querySelector("video") !== null, "the player did not open");
  await act(async () => app.account?.signOut());
  await pause(50);
  expect(Storage.unsentPlaces()).toBeNull();
});
