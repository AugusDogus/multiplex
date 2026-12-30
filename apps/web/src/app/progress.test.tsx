import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import { Library, type MediaItem } from "../client/library";
import type { Account } from "./account";
import type { Ready } from "./catalogCache";
import type { Catalog } from "./Home";
import { makePageCaches } from "./pageCache";
import { useProgress } from "./progress";
import { testPage } from "./testPage";
import type { Notices } from "./useNotice";

testPage();

const begun: MediaItem = {
  ratingKey: "1",
  key: "/library/metadata/1",
  type: "movie",
  title: "First Light",
  viewOffset: 60_000,
};

const never = () => Effect.never;

/** Home with one film that was begun, on a server that takes a mark and then answers nothing. */
async function open(
  remove: () => Effect.Effect<void, { readonly message: string }> = () => Effect.void,
) {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const ready = fromPartial<Ready>({
    session: { token: "token" },
    client: {
      scrobble: () => Effect.void,
      removeFromContinueWatching: remove,
      libraries: never,
      continueWatching: never,
      homeHubs: never,
    },
    catalog: {
      server: fromPartial({ machineIdentifier: "haus" }),
      continueWatching: [begun],
      libraries: [],
      hubs: [{ id: "added", title: "Recently Added", items: [begun] }],
    },
  });
  const shown = { catalog: ready.catalog };
  const account = fromPartial<Account>({
    edits: { pins: 0, watchlist: 0, removed: new Set<string>() },
    current: () => ({ ...ready, catalog: shown.catalog }),
    changeCatalog: (_applies: unknown, change: (now: Catalog) => Catalog) => {
      shown.catalog = change(shown.catalog);
    },
  });
  const caches = makePageCaches();
  const cache = caches.of("haus");
  const rows = [{ id: "movie.inprogress.1", title: "Continue Watching", items: [begun] }];
  await cache.hubs.read("1", () => Effect.succeed(rows));
  cache.seen.set(begun.ratingKey, begun);
  const notices = fromPartial<Notices>({ tell: () => {}, settle: () => {}, say: () => {} });
  const made: { progress?: ReturnType<ReturnType<typeof useProgress>> } = {};
  const App = () => {
    made.progress = useProgress(ready, account, caches, notices)(ready.catalog.server);
    return null;
  };
  await act(async () => root.render(<App />));
  const { progress } = made;
  if (progress === undefined) throw new Error("The app was not drawn.");
  return { shown, cache, progress };
}

test("a film marked watched is so on Home and on its own page before the server is asked again", async () => {
  const { shown, cache, progress } = await open();
  await progress.setWatched(begun, true);
  expect(shown.catalog.continueWatching).toEqual([]);
  expect(shown.catalog.hubs[0]?.items.every(Library.isWatched)).toBe(true);
  expect([...cache.seen.values()].every(Library.isWatched)).toBe(true);
  expect(cache.hubs.peek("1")?.[0]?.items).toEqual([]);
});

test("a film removed from Continue Watching is gone from the library's row too", async () => {
  const { shown, cache, progress } = await open();
  await progress.removeFromContinueWatching(begun);
  expect(shown.catalog.continueWatching).toEqual([]);
  expect(cache.hubs.peek("1")?.[0]?.items).toEqual([]);
});

test("a title of another Home's row comes back at its place when its server refuses to remove it", async () => {
  const { cache, progress } = await open(() => Effect.fail({ message: "No." }));
  const others = [2, 3].map((n) => ({ ...begun, ratingKey: String(n) }));
  const [second, third] = others;
  if (second === undefined || third === undefined) throw new Error("There are two.");
  await cache.begun.read("1", () => Effect.succeed([second, begun, third]));
  const removed = progress.removeFromContinueWatching(begun);
  expect(cache.begun.peek("1")).toEqual([second, third]);
  expect(await removed).toBe(false);
  expect(cache.begun.peek("1")).toEqual([second, begun, third]);
});
