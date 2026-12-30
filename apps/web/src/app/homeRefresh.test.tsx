import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import type { MediaItem } from "../client/library";
import type { Account } from "./account";
import type { Ready } from "./catalogCache";
import type { Catalog } from "./Home";
import { useHomeRefresh } from "./homeRefresh";
import { makePageCaches } from "./pageCache";
import { useProgress } from "./progress";
import { testPage } from "./testPage";
import type { Notices } from "./useNotice";

testPage();

const film = (ratingKey: string): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title: `Film ${ratingKey}`,
  viewOffset: 60_000,
});
const pause = (ms: number) => new Promise((done) => setTimeout(done, ms));

async function mount() {
  const { createRoot } = await import("react-dom/client");
  return createRoot(document.body.appendChild(document.createElement("div")));
}

test("Home looks again and again while it is shown, and not under another page", async () => {
  const { act } = await import("react");
  const root = await mount();
  let looks = 0;
  const Home = (props: { readonly isShown: boolean }) => {
    useHomeRefresh(props.isShown, () => (looks += 1), 40);
    return null;
  };
  await act(async () => root.render(<Home isShown />));
  expect(looks).toBe(0);
  await pause(150);
  expect(looks).toBeGreaterThanOrEqual(2);
  await act(async () => root.render(<Home isShown={false} />));
  const before = looks;
  await pause(100);
  expect(looks).toBe(before);
  // Longer away than it waits between two looks, so it looks at once.
  await act(async () => root.render(<Home isShown />));
  await pause(15);
  expect(looks).toBe(before + 1);
  await act(async () => root.unmount());
});

test("only a change in Continue Watching reads the other rows too", async () => {
  const { act } = await import("react");
  const root = await mount();
  let onServer: readonly MediaItem[] = [film("1")];
  let libraries = 0;
  const ready = fromPartial<Ready>({
    session: { token: "token" },
    client: {
      continueWatching: () => Effect.sync(() => onServer),
      libraries: () => Effect.sync(() => ((libraries += 1), [])),
      homeHubs: () => Effect.succeed([]),
    },
    catalog: {
      server: fromPartial({ machineIdentifier: "haus" }),
      continueWatching: [film("1")],
      libraries: [],
      hubs: [],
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
  const notices = fromPartial<Notices>({ settle: () => {}, remind: () => {} });
  const made: { look?: () => Promise<void> } = {};
  const App = () => {
    made.look = useProgress(ready, account, caches, notices)(ready.catalog.server).look;
    return null;
  };
  await act(async () => root.render(<App />));
  await act(async () => made.look?.());
  expect(libraries).toBe(0);
  onServer = [film("2"), film("1")];
  await act(async () => made.look?.());
  await act(async () => pause(20));
  expect(libraries).toBe(1);
  expect(shown.catalog.continueWatching.map((item) => item.ratingKey)).toEqual(["2", "1"]);
  await act(async () => root.unmount());
});
