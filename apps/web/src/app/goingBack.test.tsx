import { afterEach, beforeAll, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import type { Root } from "react-dom/client";
import type { BrowsePage } from "../client/browse";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { type LoadPage, makePageCache, type PageCache } from "./pageCache";
import { PagedGrid } from "./PagedGrid";
import { ScrollAreaProvider, useScrollPlace } from "./scrollPlace";
import { testPage } from "./testPage";
import { Browsing } from "./warm";

const browser = testPage();

/** What a browser would have laid out: a window of 800 over a list that starts 100 down the page. */
const layout = { columns: 5, rowHeight: 300 };
const resized = new Set<() => void>();
function boxOf(element: Element) {
  const top = element.tagName === "UL" ? 100 - (document.querySelector("main")?.scrollTop ?? 0) : 0;
  const height =
    element.tagName === "MAIN" ? 800 : element.tagName === "LI" ? layout.rowHeight - 20 : 0;
  return { top, height, bottom: top + height };
}
beforeAll(() => {
  Object.assign(browser.HTMLElement.prototype, {
    getBoundingClientRect(this: Element) {
      return boxOf(this);
    },
    scrollIntoView() {},
  });
  Object.defineProperty(browser.HTMLElement.prototype, "clientHeight", { get: () => 800 });
  const fakes = {
    getComputedStyle: () => ({
      rowGap: "20px",
      gridTemplateColumns: Array(layout.columns).fill("160px").join(" "),
    }),
    ResizeObserver: class {
      readonly changed: () => void;
      constructor(changed: () => void) {
        this.changed = changed;
      }
      observe() {
        resized.add(this.changed);
      }
      disconnect() {
        resized.delete(this.changed);
      }
    },
  };
  for (const [name, value] of Object.entries(fakes))
    Object.defineProperty(globalThis, name, { value, configurable: true, writable: true });
});

const film = (index: number): MediaItem => ({
  ratingKey: String(index),
  key: `/library/metadata/${index}`,
  type: "movie",
  title: `Film ${index}`,
  year: 2000,
});
const answer = (start: number, size: number, total: number): BrowsePage => ({
  rows: Array.from({ length: Math.min(size, total - start) }, (_, index) => ({
    kind: "Title",
    item: film(start + index),
  })),
  totalSize: total,
});

const answered: LoadPage = ({ start, size }) => Effect.succeed(answer(start, size, 2_040));

/** A server with `total` films, which notes the pages it is asked for. */
function server(total: number) {
  const now = { asked: [] as number[], isSilent: false };
  const load: LoadPage = ({ start, size }) => {
    now.asked.push(start / 60);
    return now.isSilent ? Effect.never : Effect.sync(() => answer(start, size, total));
  };
  return { now, load };
}

const selected: (readonly MediaItem[])[] = [];
function App(props: { readonly cache: PageCache; readonly load: LoadPage; readonly page: string }) {
  const { scrollArea, box } = useScrollPlace(props.page);
  return (
    <main {...box}>
      {props.page === "/library" ? (
        <ScrollAreaProvider value={scrollArea}>
          <Browsing
            client={fromPartial<WebClient>({})}
            server={fromPartial({ uri: "https://haus.example:32400", machineIdentifier: "haus" })}
            cache={props.cache}
          >
            <PagedGrid
              listKey="movies"
              load={props.load}
              label="Movies"
              shape="poster"
              emptyMessage="Nothing."
              onSelect={(_, list) => selected.push(list)}
            />
          </Browsing>
        </ScrollAreaProvider>
      ) : null}
    </main>
  );
}

let root: Root | undefined;
afterEach(async () => {
  const { act } = await import("react");
  await act(async () => root?.unmount());
  root = undefined;
  Object.assign(layout, { columns: 5, rowHeight: 300 });
});

const pause = (ms: number) => new Promise((done) => setTimeout(done, ms));
const area = () => {
  const found = document.querySelector("main");
  if (found === null) throw new Error("The page area is not drawn.");
  return found;
};
const card = (place: number) => document.querySelector<HTMLElement>(`[data-place="${place}"]`);
/** The places that are drawn, from the first to the last. */
const drawn = () => {
  const places = [...document.querySelectorAll<HTMLElement>("[data-place]")].map((li) =>
    Number(li.dataset["place"]),
  );
  return [places[0], places.at(-1), places.length];
};
const focusedPlace = () =>
  document.activeElement?.closest<HTMLElement>("[data-place]")?.dataset["place"];

async function open(total: number) {
  const { act } = await import("react");
  const { flushSync } = await import("react-dom");
  const { createRoot } = await import("react-dom/client");
  const made = createRoot(document.body.appendChild(document.createElement("div")));
  root = made;
  const cache = makePageCache();
  const { now, load } = server(total);
  const draw = (page: string) => made.render(<App cache={cache} load={load} page={page} />);
  const show = (page: string) => act(async () => draw(page));
  /** Back to `page`, and what was on screen in the frame that it was drawn in. */
  const back = async <A,>(page: string, look: () => A) => {
    browser.happyDOM.setURL(`http://127.0.0.1${page}`);
    window.dispatchEvent(new Event("popstate"));
    let first: A | undefined;
    await act(async () => {
      flushSync(() => draw(page));
      first = look();
    });
    return first;
  };
  /** As slowly as a page is read, or in one go. */
  const scroll = (top: number) =>
    act(async () => {
      area().scrollTop = top;
      area().dispatchEvent(new Event("scroll"));
      await pause(200);
    });
  const press = (key: string) =>
    act(async () => {
      document.activeElement?.dispatchEvent(
        new KeyboardEvent("keydown", { key, bubbles: true, cancelable: true }),
      );
    });
  await show("/library");
  return { act, cache, now, show, back, scroll, press };
}

test("a long library draws and reads what is near the window, and tells how long it is", async () => {
  const { now, scroll } = await open(2_040);
  expect(now.asked).toEqual([0]);
  expect(drawn()).toEqual([0, 24, 25]);
  expect(card(24)?.textContent).toContain("Film 24");
  await scroll(60_100);
  // Row 200 is at the top now: from 800 above it to 800 below the window.
  expect(drawn()).toEqual([985, 1_029, 45]);
  expect(now.asked).toEqual([0, 16, 17]);
  expect(card(1_000)?.textContent).toContain("Film 1000");
  expect(card(1_000)?.getAttribute("aria-posinset")).toBe("1001");
  expect(card(1_000)?.getAttribute("aria-setsize")).toBe("2040");
});

test("a small library is one request, all of it drawn, and its cards say nothing of places", async () => {
  const { now, scroll } = await open(42);
  expect(now.asked).toEqual([0]);
  expect(drawn()).toEqual([0, 41, 42]);
  expect(card(0)?.textContent).toContain("Film 0");
  expect(card(41)?.textContent).toContain("Film 41");
  expect(card(0)?.hasAttribute("aria-setsize")).toBe(false);
  await scroll(1_500);
  expect(drawn()).toEqual([0, 41, 42]);
  expect(now.asked).toEqual([0]);
});

test("a library of a few pages is all there for the browser's search, but is read as it is reached", async () => {
  const { now, scroll } = await open(200);
  expect(drawn()).toEqual([0, 199, 200]);
  expect(now.asked).toEqual([0]);
  await scroll(3_500);
  expect(now.asked).toEqual([0, 1]);
  expect(drawn()).toEqual([0, 199, 200]);
});

test("Back shows the same titles at the same place in its first frame, from far down", async () => {
  const { now, show, back, scroll } = await open(2_040);
  await scroll(60_100);
  await show("/film");
  now.isSilent = true;
  now.asked = [];
  const first = await back("/library", () => [area().scrollTop, card(1_000)?.textContent]);
  expect(first?.[0]).toBe(60_100);
  expect(first?.[1]).toContain("Film 1000");
  expect(drawn()).toEqual([985, 1_029, 45]);
  expect(now.asked).toEqual([]);
});

test("Back finds the film that was opened after the window has become narrower", async () => {
  const { act, show, back, scroll } = await open(2_040);
  await scroll(60_100);
  const before = 100 + 201 * 300 - area().scrollTop;
  await act(async () => card(1_007)?.querySelector("a")?.click());
  // Whatever is near it goes with it, for a photo to turn to.
  expect(selected.at(-1)?.map((item) => item.ratingKey)).toContain("1007");
  await show("/film");
  Object.assign(layout, { columns: 3, rowHeight: 400 });
  const top = await back("/library", () => area().scrollTop);
  // Film 1007 is in row 335 of 3 now, as far from the top of the window as it was.
  expect(100 + 335 * 400 - (top ?? 0)).toBe(before);
  expect(card(1_007)?.textContent).toContain("Film 1007");
});

test("a window that changes its width keeps the titles that were looked at", async () => {
  const { act, scroll } = await open(2_040);
  await scroll(60_100);
  const widen = (columns: number, rowHeight: number) =>
    act(async () => {
      Object.assign(layout, { columns, rowHeight });
      for (const changed of resized) changed();
      area().dispatchEvent(new Event("scroll"));
    });
  await widen(8, 260);
  await widen(4, 330);
  await widen(5, 300);
  expect(area().scrollTop).toBe(60_100);
  expect(drawn()).toEqual([985, 1_029, 45]);
});

test("a mark changes what is kept at once, and has only the pages near the window read again", async () => {
  const { act, cache, now, scroll } = await open(2_040);
  await scroll(30_100);
  await scroll(60_100);
  now.asked = [];
  now.isSilent = true;
  await act(async () => cache.mark(film(1_000), true));
  expect(card(1_000)?.textContent).toContain("Watched");
  expect(card(999)?.textContent).not.toContain("Watched");
  expect(now.asked).toEqual([16, 17]);
});

test("what flies by is not asked for", async () => {
  const { act, now } = await open(2_040);
  now.asked = [];
  await act(async () => {
    for (let top = 0; top <= 90_100; top += 5_300) {
      area().scrollTop = top;
      area().dispatchEvent(new Event("scroll"));
    }
    // Its place is there all the same.
    expect(drawn()[0]).toBeGreaterThan(1_000);
  });
  expect(now.asked).toEqual([]);
  await act(async () => pause(200));
  expect(now.asked).toEqual([24, 25]);
});

test("arrows lead to titles that are not drawn yet, and the focus waits there for them", async () => {
  const { act, now, press } = await open(2_040);
  await act(async () => card(3)?.querySelector("a")?.focus());
  for (let times = 0; times < 5; times += 1) await press("ArrowDown");
  await press("ArrowRight");
  expect(focusedPlace()).toBe("29");
  now.isSilent = true;
  // Page 1 does not come, so there are only boxes from place 60 on.
  for (let times = 0; times < 7; times += 1) await press("ArrowDown");
  expect(focusedPlace()).toBe("64");
  expect(document.activeElement?.getAttribute("aria-label")).toBe("Title 65 of 2040");
});

test("the focus goes over to the title when it comes, and stays when its row leaves the window", async () => {
  const { act, cache, now, scroll } = await open(2_040);
  now.isSilent = true;
  await scroll(60_100);
  const box = card(1_000)?.querySelector<HTMLElement>("[tabindex]");
  await act(async () => box?.focus());
  expect(document.activeElement?.getAttribute("aria-label")).toBe("Title 1001 of 2040");
  await act(async () => {
    cache.listPages.set("movies#16", { rows: answer(960, 60, 2_040).rows, claimed: 2_040 });
    await cache.readList("movies", 3, answered);
  });
  expect(document.activeElement?.tagName).toBe("A");
  expect(focusedPlace()).toBe("1000");
  await scroll(1_000);
  expect(focusedPlace()).toBe("1000");
  expect(drawn()[1]).toBe(1_004);
});
