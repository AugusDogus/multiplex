/** What the viewer does before the account has answered, and in Search. */
import { expect, test } from "bun:test";
import { Storage } from "./storage";
import { testApp } from "./testApp";

const { act, browser, app, servers, render, openHome, until, address, page, click, press, go } =
  testApp();

const primary = (href: string) => `nav[aria-label="Primary"] a[href="${href}"]`;

/** What the phone's bar says that is open. */
const marked = () =>
  [...document.querySelectorAll('nav[aria-label="Primary"] [aria-current]')].map(
    (entry) => entry.textContent,
  );

/** Goes to the page `at` as Back and Forward do. */
async function visit(at: string) {
  browser.history.pushState({ mpxDepth: 1 }, "", at);
  await act(async () => window.dispatchEvent(new Event("popstate")));
}

/** Signs in to servers that take their time, which shows the app's frame. */
async function openSlowly() {
  servers.haus.delayMs = 250;
  browser.happyDOM.setURL("http://127.0.0.1/");
  await render();
  await act(async () => void app.account?.openProfile(servers.client, servers.token));
  expect(app.account?.screen.kind).toBe("Reaching");
}

const searchField = () => document.querySelector<HTMLInputElement>("[data-search-field]");

async function type(words: string) {
  const field = document.querySelector("[data-search-field]");
  if (field === null) throw new Error("There is no field.");
  await act(async () => {
    Object.getOwnPropertyDescriptor(browser.HTMLInputElement.prototype, "value")?.set?.call(
      field,
      words,
    );
    field.dispatchEvent(new Event("input", { bubbles: true }));
  });
}

test("a tab pressed while the server is awaited stays open once it answers", async () => {
  await openSlowly();
  expect(document.querySelector("main [aria-busy=true]")).not.toBeNull();
  expect(document.body.textContent).not.toMatch(/Connecting|Signed in as/);
  await click(primary("/library"));
  expect(address()).toBe("/library");
  expect(document.querySelector(primary("/library"))?.getAttribute("aria-current")).toBe("page");
  await until(() => app.account?.screen.kind === "Ready", "the server did not answer");
  expect(address()).toContain("/library");
  expect(document.title).toContain("Movies");
  await until(() => page().includes("Afterglow"), "the library is empty");
});

test("Back and Settings work before the server answers", async () => {
  await openSlowly();
  await click(primary("/library"));
  await go("back");
  expect(address()).toBe("/");
  await visit("/settings/appearance");
  expect(address()).toBe("/settings/appearance");
  expect(page()).toContain("Color scheme");
  await until(() => app.account?.screen.kind === "Ready", "the server did not answer");
  expect(page()).toContain("Color scheme");
});

test("what is typed before the server answers is searched for then, and remembered", async () => {
  await openSlowly();
  await visit("/search");
  await type("after");
  await until(() => app.account?.screen.kind === "Ready", "the server did not answer");
  await until(() => document.querySelector('main a[href^="/item/"]') !== null, "nothing was found");
  const profile = app.account?.current()?.session.user.uuid ?? "";
  expect(Storage.recentSearches(profile)).toEqual([]);
  await click('main a[href^="/item/"]');
  expect(address()).toContain("/item/");
  expect(Storage.recentSearches(profile)).toEqual(["after"]);
  // It is there the next time, and goes with its X.
  await go("back");
  await type("");
  expect(page()).toContain("Recent");
  await press("Remove after");
  expect(page()).not.toContain("Recent");
});

test("Search offers the categories of the pinned libraries, and a tile opens a page that leads back", async () => {
  await openHome();
  await visit("/search");
  const tile = 'ul[aria-label="Movies categories"] a';
  await until(() => document.querySelector(tile) !== null, "there are no categories");
  expect(document.querySelectorAll(tile).length).toBeLessThanOrEqual(6);
  const category = document.querySelector(tile)?.textContent ?? "";
  await click(tile);
  expect(address()).toMatch(/^\/hub\?key=%2Flibrary%2Fsections%2F1%2Fall%3Fgenre%3D\d+/);
  expect(marked()).toEqual(["Search"]);
  await until(() => page().includes(category), "the page does not say what it lists");
  await click('header a[href="/search"]');
  await until(() => address() === "/search", "the way back leads elsewhere");
  expect(document.querySelector(tile)).not.toBeNull();
});

test("Settings belongs to You in the phone's bar, and a title to where it was opened from", async () => {
  await openHome();
  expect(marked()).toEqual(["Home"]);
  await visit("/settings/playback");
  expect(marked().map((entry) => entry?.endsWith("You"))).toEqual([true]);
  await visit("/library?section=1&pivot=library");
  await until(() => document.querySelector("[data-place] a") !== null, "the library is empty");
  await click("[data-place] a");
  await until(() => address().startsWith("/item/"), "the title did not open");
  expect(marked()).toEqual(["Library"]);
});

test("pressing Search puts the cursor in its field at once, and coming back to it does not", async () => {
  browser.happyDOM.setViewport({ width: 390, height: 844 });
  await openHome();
  const entry = document.querySelector<HTMLElement>(primary("/search"));
  // Before anything else runs, or an iPhone keeps its keyboard closed.
  await act(async () => {
    entry?.click();
    expect(searchField()).not.toBeNull();
    expect(document.activeElement).toBe(searchField());
  });
  const tile = 'ul[aria-label="Movies categories"] a';
  await until(() => document.querySelector(tile) !== null, "there are no categories");
  // A tap on a link leaves the cursor where it is on an iPhone.
  expect(document.activeElement).toBe(searchField());
  await click(tile);
  await until(() => address().startsWith("/hub"), "the category did not open");
  await go("back");
  await until(() => searchField() !== null, "Search is not back");
  expect(document.activeElement).not.toBe(searchField());
  // Pressed again there, it is for typing.
  await click(primary("/search"));
  expect(document.activeElement).toBe(searchField());
  browser.happyDOM.setViewport({ width: 1280, height: 800 });
});
