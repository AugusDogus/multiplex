import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import type { BrowsePage } from "../client/browse";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { makePageCache, type PageCache } from "./pageCache";
import { PagedGrid } from "./PagedGrid";
import { testPage } from "./testPage";
import { Browsing } from "./warm";

testPage();

const film = (index: number): MediaItem => ({
  ratingKey: String(index),
  key: `/library/metadata/${index}`,
  type: "movie",
  title: `Film ${index}`,
});
const answer = (start: number, size: number): BrowsePage => ({
  items: Array.from({ length: size }, (_, index) => film(start + index)),
  received: size,
  totalSize: 500,
});

const Page = (props: {
  readonly cache: PageCache;
  readonly load: Parameters<typeof PagedGrid>[0]["load"];
}) => (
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
      onSelect={() => {}}
    />
  </Browsing>
);
const titles = () => document.querySelectorAll("li").length;

test("a library opened again has every page it had on its first frame", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const container = document.body.appendChild(document.createElement("div"));
  const cache = makePageCache();
  await cache.lists.read("movies", () =>
    Effect.succeed({ items: answer(0, 180).items, next: 180, totalSize: 500 }),
  );
  cache.expire();
  const asked: number[] = [];
  const later = Promise.withResolvers<BrowsePage>();
  const root = createRoot(container);
  await act(async () =>
    root.render(
      <Page
        cache={cache}
        load={({ size }) => {
          asked.push(size);
          return Effect.promise(() => later.promise);
        }}
      />,
    ),
  );
  // Drawn before the server has answered, and read again as a whole behind that.
  expect(titles()).toBe(180);
  expect(asked).toEqual([180]);
  const [first] = document.querySelectorAll("li");
  await act(async () => later.resolve(answer(0, 180)));
  expect(titles()).toBe(180);
  expect(document.querySelector("li")).toBe(first ?? null);
  await act(async () => root.unmount());
});
