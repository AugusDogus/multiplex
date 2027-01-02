import { expect, test } from "bun:test";
import { testApp } from "./testApp";

const { act, servers, until, shows, address, page, click, press, go, ...rest } = testApp();
const { openHome, reload, hasButton } = rest;

/** The page of the account's own server, at `query`, as a link opens it. */
async function open(query = "") {
  await openHome();
  await reload(`/server${query}`);
}
const watching = (viewers: unknown) =>
  fetch(new URL("/emulate/watching", servers.haus.url), {
    method: "POST",
    body: JSON.stringify(viewers),
  });
/** Follows an address in the page, as a choice in one of its menus does. */
const follow = (query: string) =>
  act(async () => {
    window.history.pushState({ mpxDepth: 1 }, "", `/server${query}`);
    window.dispatchEvent(new Event("popstate"));
  });
const rows = () => [...document.querySelectorAll('ol[aria-label="What was played"] > li')];
const askedOf = (path: string) =>
  servers.haus.asked.filter((request) => request.startsWith(`GET ${path}`));

test("nobody else gets a way in, nor asks the server when an address leads there", async () => {
  await open("?server=cabin");
  await shows("Only the owner of Cabin can see who watches on it.");
  expect(servers.cabin.asked.some((request) => /sessions|accounts/.test(request))).toBe(false);
});

test("whoever watches comes and goes by itself, and the others stay where they are", async () => {
  const sam = { account: 81, ratingKey: "203", converts: ["audio"], kbps: 4200, device: "Pixel" };
  const alex = { account: 82, ratingKey: "101", state: "paused", kbps: 900, device: "Chrome" };
  await watching([sam]);
  await open();
  await shows("Converting audio · 4.2 Mbps");
  expect(page()).toContain("S1 · E1 · Orbit 1");
  const card = document.querySelector('ul[aria-label="Now playing"] > li');
  await watching([sam, alex]);
  // As when the viewer comes back to the tab, which does not wait for the next time.
  await act(async () => void document.dispatchEvent(new Event("visibilitychange")));
  await shows("Original · 900 kbps");
  const cards = document.querySelectorAll('ul[aria-label="Now playing"] > li');
  expect(cards).toHaveLength(2);
  expect(cards[0] === card).toBe(true);
  await watching([]);
  await act(async () => void document.dispatchEvent(new Event("visibilitychange")));
  await shows("Nobody is watching right now.");
});

test("the history loads on, and a title opens its page", async () => {
  await open("?tab=history");
  await until(() => rows().length === 160, "The whole history is not there");
  expect(rows()[0]?.textContent).toContain("Viewer 1");
  // Each play is there once, and a title that was deleted opens nothing.
  const deleted = rows().find((row) => row.textContent?.includes("Night Ferry"));
  expect(deleted?.querySelector("a")).toBeNull();
  const link = document.querySelector('ol[aria-label="What was played"] a');
  const to = link?.getAttribute("href") ?? "";
  expect(to).toMatch(/^\/item\/\d+\?server=multiplex-local-pms$/);
  await click('ol[aria-label="What was played"] a');
  await until(() => address() === to, "The title did not open");
  await go("back");
  await until(() => rows().length === 160, "The history did not come back as it was");
});

test("the rows stay while a filter loads, which the address keeps", async () => {
  await open("?tab=history");
  await until(() => rows().length === 160, "The whole history is not there");
  servers.haus.delayMs = 150;
  await follow("?tab=history&person=81");
  expect(rows()).toHaveLength(160);
  await until(() => rows().length < 160, "The filter did not apply");
  expect(rows().every((row) => row.textContent?.includes("Sam & Jo"))).toBe(true);
  servers.haus.delayMs = 0;
  await follow("?tab=history&person=81&section=2");
  await until(() => !page().includes("First Light"), "The library did not apply");
  expect(rows().length).toBeGreaterThan(0);
  expect(rows().every((row) => row.textContent?.includes("Sam & Jo"))).toBe(true);
  await go("back");
  await go("back");
  await until(() => rows().length === 160, "Everybody's did not come back");
});

test("a filter that does not load leaves the way to another one", async () => {
  await open("?tab=history&person=81");
  await until(() => rows().length > 0, "Nothing of Sam and Jo");
  servers.haus.failsOn = "/status/sessions/history/all";
  await follow("?tab=history&person=82");
  await shows("Could not load the history.");
  expect(hasButton("Person: Alex")).toBe(true);
  await go("back");
  await until(() => rows().length > 0, "The rows did not come back");
});

test("the most played are counted for the time that is asked for", async () => {
  await open("?tab=top&days=7");
  await shows("Last 7 Days");
  await until(() => document.querySelector('section[aria-label="Movies"] li') !== null, "No films");
  const week = page();
  await follow("?tab=top&days=365");
  expect(page()).toContain("TV Shows");
  await until(() => page() !== week, "The year did not come");
  const since = new URL(askedOf("/status/sessions/history/all").at(-1)?.slice(4) ?? "", "http://h")
    .searchParams;
  expect(Number(since.get("viewedAt>"))).toBeCloseTo(Date.now() / 1000 - 365 * 86_400, -2);
});

test("a long list of the most played is folded", async () => {
  const films = Array.from({ length: 12 }, (_, index) => ({
    historyKey: `/status/sessions/history/${index}`,
    ratingKey: String(900 + index),
    title: `Film ${"ABCDEFGHIJKL".charAt(index)}`,
    type: "movie",
    viewedAt: Math.floor(Date.now() / 1000) - index,
    accountID: 1,
  }));
  servers.haus.rewrite = (path, body) =>
    path === "/status/sessions/history/all"
      ? JSON.stringify({ MediaContainer: { size: 12, totalSize: 12, Metadata: films } })
      : body;
  await open("?tab=top");
  await shows("Film J");
  expect(page()).not.toContain("Film K");
  await press("Show 2 More");
  expect(page()).toContain("Film L");
  expect(hasButton("Show 2 More")).toBe(false);
});

test("a server that refuses says so, with a way to ask again", async () => {
  servers.haus.failsOn = "/status/sessions";
  await open();
  await shows("Could not load who is watching.");
  expect(hasButton("Try Again")).toBe(true);
  servers.haus.failsOn = undefined;
  await press("Try Again");
  await shows("Nobody is watching right now.");
});

test("no profile that somebody else manages is taken for the owner", async () => {
  servers.plex.rewrite = (path, body) =>
    path === "/api/v2/user" ? body.replace('"restricted":false', '"restricted":true') : body;
  await open();
  await shows("Only the owner of Haus can see who watches on it.");
});
