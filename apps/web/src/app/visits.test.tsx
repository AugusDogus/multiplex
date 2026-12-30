/** The whole app over an account with two servers that number their titles alike. */
import { expect, test } from "bun:test";
import { Endpoints } from "../client/config";
import { Storage } from "./storage";
import { testApp } from "./testApp";

const {
  act,
  browser,
  app,
  servers,
  replaceServers,
  render,
  openHome,
  cabinMovies,
  listCabin,
  pause,
  until,
  address,
  page,
  click,
  hasButton,
  press,
  go,
} = testApp();
const home = "multiplex-local-pms";

const openCabinLibrary = async () => {
  await listCabin();
  await click(cabinMovies);
  await until(() => address().includes("server=cabin"), "Cabin did not open");
};

test("Home stays on its server while a library of another one is open", async () => {
  await openHome();
  expect(page()).toContain("Afterglow");
  await openCabinLibrary();
  await until(() => page().includes("Low Tide"), "Cabin's library is empty");
  expect(page()).not.toContain("Afterglow");
  // The next start opens Home on Haus.
  expect(Storage.server()).toBe(home);
  servers.haus.mode = "Hangs";
  await go("back");
  expect(address()).toBe("/");
  expect(page()).toContain("Afterglow");
  expect(page()).not.toContain("Low Tide");
});

test("the same number on two servers never shows, marks or reopens the other one's title", async () => {
  await openHome();
  await click('main a[href="/item/102?server=multiplex-local-pms"]');
  await until(() => document.title.includes("Afterglow"), "Afterglow did not open");
  await openCabinLibrary();
  await until(
    () => document.querySelector('main a[href="/item/102?server=cabin"]') !== null,
    "Low Tide is not there",
  );
  await click('main a[href="/item/102?server=cabin"]');
  await until(() => document.title.includes("Low Tide"), "Low Tide did not open");
  await pause(50);
  expect(page()).not.toContain("Afterglow");
  servers.haus.asked.length = 0;
  servers.cabin.asked.length = 0;
  await press("Mark Watched");
  await until(() => servers.cabin.asked.some((asked) => asked.includes("scrobble")), "no mark");
  expect(servers.haus.asked.filter((asked) => asked.includes("scrobble"))).toEqual([]);

  // Each address goes back to its own title.
  await go("back");
  await go("back");
  expect(address()).toBe("/item/102?server=multiplex-local-pms");
  expect(document.title).toContain("Afterglow");
  expect(page()).not.toContain("Low Tide");
  await go("back");
  expect(page()).toContain("Continue Watching");
});

test("what the account keeps is the same on Home after it changed on another server", async () => {
  await openHome();
  await openCabinLibrary();
  await until(() => page().includes("Low Tide"), "Cabin's library is empty");
  const cabin = app.account?.current()?.visited.get("cabin");
  expect(cabin?.watchlist?.map(({ title }) => title)).toEqual(["Afterglow"]);
  expect(cabin?.pinned).toHaveLength(2);
  // As adding a title to the watchlist does, and pinning a library.
  await act(async () =>
    app.account?.changeAccount(servers.token, (now) => ({ ...now, watchlist: [], pinned: [] })),
  );
  expect(page()).toContain("Low Tide");
  await go("back");
  expect(address()).toBe("/");
  expect(app.account?.current()?.catalog).toMatchObject({ watchlist: [], pinned: [] });
  expect(page()).not.toContain("Watchlist");
});

test("choosing a server in Settings moves Home, now and for the next start", async () => {
  await openHome();
  await act(async () => app.page?.setModal({ kind: "None" }));
  browser.history.pushState({ mpxDepth: 1 }, "", "/settings/appearance");
  await act(async () => window.dispatchEvent(new Event("popstate")));
  await until(() => hasButton("Cabin"), "there are no servers to choose from");
  await press("Cabin");
  await until(() => address() === "/", "Home did not open");
  expect(page()).toContain("Low Tide");
  expect(Storage.server()).toBe("cabin");
  // Where Home was before is a server like any other now.
  expect([...(app.account?.current()?.visited.keys() ?? [])]).toEqual([home]);
});

test("a link to another server opens there, and Home is still the one used last", async () => {
  Storage.saveServer(home);
  browser.happyDOM.setURL("http://127.0.0.1/item/102?server=cabin");
  await render();
  void app.account?.signIn(Endpoints.emulator(servers.plex.url.origin));
  await until(() => app.account?.screen.kind === "Linking", "there is no PIN");
  const { screen } = app.account ?? {};
  if (screen?.kind !== "Linking") throw new Error("There is no PIN.");
  await servers.approve(screen.pin.id);
  await until(() => document.title.includes("Low Tide"), "the link did not open");
  expect(address()).toBe("/item/102?server=cabin");
  await until(
    () => app.account?.current()?.catalog.server.machineIdentifier === home,
    "Home did not come back",
  );
  expect(document.title).toContain("Low Tide");
  await click('a[href="/"]');
  expect(page()).toContain("Continue Watching");
  expect(page()).toContain("Afterglow");
  expect(Storage.server()).toBe(home);
});

test("a library of a slow server opens at once, and so does the page left there before", async () => {
  await openHome();
  await listCabin();
  servers.cabin.delayMs = 400;
  await click(cabinMovies);
  // Before Cabin has said anything more, its page is there and Home's is not.
  expect(address()).toBe("/library?section=1&server=cabin");
  expect(document.title).toContain("Movies");
  expect(page()).not.toContain("Afterglow");
  expect(document.querySelector("[aria-busy=true]")).not.toBeNull();
  await until(() => page().includes("Low Tide"), "Cabin's library is empty");
  await until(
    () => app.account?.current()?.visited.get("cabin")?.partial === undefined,
    "the rest of Cabin was not read",
  );
  await go("back");
  expect(page()).toContain("Afterglow");
  await go("forward");
  expect(page()).toContain("Low Tide");
});

test("a server that stops answering says so on its own page, and Home is as it was", async () => {
  await openHome();
  await listCabin();
  servers.cabin.mode = 503;
  await click(cabinMovies);
  expect(address()).toBe("/library?section=1&server=cabin");
  await until(() => hasButton("Try Again") || hasButton("Try again"), "nothing says why");
  await go("back");
  expect(page()).toContain("Afterglow");
  expect(Storage.server()).toBe(home);
});

test("a mark made while the rest of a server is read is not undone by it", async () => {
  await openHome();
  await listCabin();
  servers.cabin.delayMs = 150;
  await click(cabinMovies);
  await until(() => page().includes("Low Tide"), "Cabin's library is empty");
  await click('main a[href="/item/101?server=cabin"]');
  await until(() => hasButton("Mark Watched"), "First Light did not open");
  await press("Mark Watched");
  await until(() => hasButton("Mark Unwatched"), "it was not marked");
  await pause(700);
  expect(hasButton("Mark Unwatched")).toBe(true);
  const now = app.account?.current()?.visited.get("cabin");
  expect(now?.continueWatching.map(({ ratingKey }) => ratingKey)).not.toContain("101");
});

const row = () => {
  const heading = [...document.querySelectorAll("main h2")].find(
    (h2) => h2.textContent === "Continue Watching",
  );
  return [...(heading?.closest("section")?.querySelectorAll("a[aria-label]") ?? [])].map((card) =>
    card.getAttribute("href"),
  );
};
const onHaus = "/item/101?server=multiplex-local-pms";
const onCabin = "/item/101?server=cabin";
async function openJoinedHome() {
  await replaceServers({ pinsCabin: true });
  await openHome();
}

test("Continue Watching has what is in progress on both servers, and each card is its server's", async () => {
  await openJoinedHome();
  await until(() => row().length === 2, "Cabin's film did not join");
  expect(row().toSorted()).toEqual([onCabin, onHaus]);
  expect(servers.cabin.asked).toContain("GET /hubs/continueWatching?contentDirectoryID=1");

  // Opened from the card, Back leads to Home as it was.
  await click(`main a[href="${onCabin}"]`);
  await until(() => document.title.includes("First Light"), "Cabin's film did not open");
  expect(address()).toBe(onCabin);
  expect(page()).toContain("Cabin");
  await go("back");
  expect(row()).toHaveLength(2);

  servers.haus.asked.length = 0;
  servers.cabin.asked.length = 0;
  await press("Play First Light", row().indexOf(onCabin));
  await until(() => address() === "/watch/101?server=cabin", "the player did not open");
  await until(
    () => servers.cabin.asked.some((asked) => asked.includes("/library/metadata/101")),
    "Cabin was not asked for the film",
  );
  expect(servers.haus.asked.filter((asked) => /metadata/.test(asked))).toEqual([]);
  await go("back");
  expect(row()).toHaveLength(2);
});

test("a server that is slow or fails is left out until it answers", async () => {
  await replaceServers({ pinsCabin: true });
  servers.cabin.failsOn = "/hubs/continueWatching";
  await openHome();
  await until(
    () => servers.cabin.asked.some((asked) => asked.includes("/hubs/continueWatching")),
    "Cabin was not asked",
  );
  await pause(50);
  expect(row()).toEqual([onHaus]);
  expect(document.querySelector("[role=alert]")).toBeNull();
  servers.cabin.failsOn = undefined;
  await openCabinLibrary();
  await go("back");
  await until(() => row().length === 2, "Cabin's film did not join");
});

test("a mark on a title of the row reaches only its own server, and takes only its own card out", async () => {
  await openJoinedHome();
  await until(() => row().length === 2, "Cabin's film did not join");
  servers.haus.asked.length = 0;
  await click(`main a[href="${onCabin}"]`);
  await until(() => hasButton("Mark Watched"), "Cabin's film did not open");
  await press("Mark Watched");
  await until(() => hasButton("Mark Unwatched"), "it was not marked");
  await go("back");
  expect(row()).toEqual([onHaus]);
  expect(servers.haus.asked.filter((asked) => /scrobble|actions/.test(asked))).toEqual([]);
});
