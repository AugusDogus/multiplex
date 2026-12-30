import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import { ItemNotFound } from "../client/errors";
import type { MediaItem } from "../client/library";
import { useAddress } from "./address";
import type { Ready } from "./catalogCache";
import { itemPages } from "./items";
import { navigation } from "./navigation";
import { type Stage, usePage } from "./page";
import { makePageCaches } from "./pageCache";
import { testPage } from "./testPage";

const browser = testPage();

const film: MediaItem = {
  ratingKey: "101",
  key: "/library/metadata/101",
  type: "movie",
  title: "First Light",
};

const readyWith = (
  details: Ready["client"]["details"],
  continueWatching: readonly MediaItem[] = [],
): Ready => ({
  client: fromPartial({ details }),
  session: fromPartial({}),
  servers: [],
  visited: new Map(),
  catalog: {
    server: fromPartial({ machineIdentifier: "haus", name: "Haus" }),
    libraries: [],
    channels: [],
    continueWatching,
    hubs: [],
    pinned: [],
  },
});

/** What each frame has open over Home, and what the viewer is told, from the address of `film`. */
async function opened(ready: Ready) {
  browser.happyDOM.setURL("http://127.0.0.1/item/101?server=haus");
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const drawn: Stage["kind"][] = [];
  const said: string[] = [];
  const notices = fromPartial<Parameters<typeof navigation>[3]>({
    say: (topic: string) => said.push(topic),
    settle: () => {},
  });
  const caches = makePageCaches();
  const seats = fromPartial<Parameters<typeof navigation>[2]>({ moveOn: () => {} });
  function App() {
    const page = usePage();
    const nav = navigation(ready, page, seats, notices);
    const items = itemPages(ready, caches, page, nav, notices);
    useAddress(ready, "haus", "Live", page, fromPartial({ nav, items }), notices);
    if (drawn.at(-1) !== page.stage.kind) drawn.push(page.stage.kind);
    return null;
  }
  await act(async () => root.render(<App />));
  await act(async () => root.unmount());
  return { drawn, said, address: window.location.pathname };
}

test("the address of a film shows its page being opened, then the film, and never Home", async () => {
  const { drawn, address } = await opened(readyWith(() => Effect.succeed(film)));
  expect(drawn).toEqual(["Opening", "Details"]);
  expect(address).toBe("/item/101");
});

test("a film that is known already needs no answer from the server", async () => {
  const { drawn } = await opened(readyWith(() => Effect.never, [film]));
  expect(drawn.at(-1)).toBe("Details");
});

test("a film that the server does not have leaves the viewer on Home, with why", async () => {
  const gone = new ItemNotFound({ key: film.key, message: "Gone.", detail: "Gone." });
  const { drawn, said, address } = await opened(readyWith(() => Effect.fail(gone)));
  expect(drawn).toEqual(["Opening", "None"]);
  expect(said).toContain("Address");
  expect(address).toBe("/");
});
