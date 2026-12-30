import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { Details } from "./Details";
import { testPage } from "./testPage";

testPage();

const episode: MediaItem = {
  ratingKey: "12",
  key: "/library/metadata/12",
  type: "episode",
  title: "The Second One",
  index: 2,
  parentIndex: 1,
  parentRatingKey: "11",
  grandparentRatingKey: "10",
  grandparentTitle: "A Show",
  Media: [fromPartial({ Part: [fromPartial({ key: "/parts/12" })] })],
};

const noop = () => {};

/** Whether the browser was left to follow the link itself. */
function press(text: string) {
  const link = [...document.querySelectorAll("a")].find((a) => a.textContent === text);
  if (link === undefined) throw new Error(`There is no link "${text}".`);
  return link.dispatchEvent(new MouseEvent("click", { bubbles: true, cancelable: true }));
}

test("the show and the season on an episode's page open without leaving the app", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const opened: string[] = [];
  await act(async () =>
    root.render(
      <Details
        client={fromPartial<WebClient>({ details: () => Effect.succeed(episode) })}
        catalog={{
          server: fromPartial({
            machineIdentifier: "haus",
            name: "Haus",
            uri: "https://haus.example:32400",
          }),
          libraries: [],
          channels: [],
          continueWatching: [],
          hubs: [],
          pinned: [],
        }}
        item={episode}
        watchlist={{ kind: "Unknown" }}
        onSelect={noop}
        onOpenKey={(ratingKey) => opened.push(ratingKey)}
        onPlay={noop}
        onWatchTogether={noop}
        onOpenPerson={noop}
        onChanged={noop}
        onSetWatchlist={() => Promise.resolve(true)}
        onRemoveFromContinueWatching={() => Promise.resolve(true)}
      />,
    ),
  );
  expect(press("A Show")).toBe(false);
  expect(press("S1 · E2")).toBe(false);
  expect(opened).toEqual(["10", "11"]);
  await act(async () => root.unmount());
});
