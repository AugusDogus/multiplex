/** A library while another order or filter of it is on its way. */
import { expect, test } from "bun:test";
import { testApp } from "./testApp";

const { act, browser, servers, openHome, until, click } = testApp();

const movies = 'a[href="/library?section=1&server=multiplex-local-pms"]';
const tiles = () =>
  [...document.querySelectorAll("[data-place] h3")].map((title) => title.textContent);
const sortButton = () => document.querySelector<HTMLElement>('main [aria-label^="Sort by"]');

/** Goes to the library in another order, as its menu does. */
async function sortBy(order: string) {
  const at = `/library?section=1&pivot=library&sort=${order}&server=multiplex-local-pms`;
  browser.history.pushState({ mpxDepth: 1 }, "", at);
  await act(async () => window.dispatchEvent(new Event("popstate")));
}

test("the titles and how many there are stay until the next order is there", async () => {
  await openHome();
  await click(movies);
  await click('nav[aria-label="Library views"] a[href*="pivot=library"]');
  await until(() => tiles().length > 0, "the library is empty");
  await until(() => sortButton() !== null, "there is nothing to sort by");
  const before = tiles();
  const counted = () =>
    document.querySelector("main")?.textContent?.includes(`${before.length} items`);
  expect(counted()).toBe(true);

  servers.haus.delayMs = 250;
  await sortBy("year%3Adesc");
  // The button says at once what was chosen, and turns while that is asked for.
  expect(sortButton()?.getAttribute("aria-label")).toContain("Year");
  expect(sortButton()?.querySelector(".animate-spin")).not.toBeNull();
  const seen: { readonly tiles: number; readonly counted: boolean | undefined }[] = [];
  await until(() => {
    seen.push({ tiles: tiles().length, counted: counted() });
    return sortButton()?.querySelector(".animate-spin") === null;
  }, "the new order does not come");
  expect(seen.length).toBeGreaterThan(3);
  expect(new Set(seen.map((now) => JSON.stringify(now))).size).toBe(1);
  expect(tiles().toSorted()).toEqual(before.toSorted());
  expect(document.querySelector("main [aria-busy=true]")).toBeNull();
});
