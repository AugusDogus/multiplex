import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { makePageCache } from "./pageCache";
import { ServerImages } from "./serverImages";
import { testPage } from "./testPage";
import { Browsing, useWarm, type Warm } from "./warm";

testPage();

test("getting a page ready reads about it and its pictures, and never starts a stream", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const show: MediaItem = {
    ratingKey: "10",
    key: "/library/metadata/10",
    type: "show",
    title: "A Show",
    thumb: "/library/metadata/10/thumb/1",
    art: "/library/metadata/10/art/1",
  };
  const answers = {
    details: () => Effect.succeed(show),
    children: () => Effect.succeed([]),
    sectionHubs: () => Effect.succeed([{ id: "new", title: "New", items: [show] }]),
    image: () => Effect.succeed(new Blob(["picture"])),
  };
  const used = new Set<string>();
  // Whatever else it asked for would be noted here, and then fail for want of an answer.
  const client = new Proxy(fromPartial<WebClient>(answers), {
    get: (target, name, receiver) => {
      used.add(String(name));
      return Reflect.get(target, name, receiver);
    },
  });
  const server = fromPartial<Parameters<typeof Browsing>[0]["server"]>({
    uri: "https://haus.example:32400",
    machineIdentifier: "haus",
  });
  const made: { warm?: Warm | undefined } = {};
  const Page = () => {
    made.warm = useWarm();
    return null;
  };
  await act(async () =>
    root.render(
      <ServerImages client={client} server={server}>
        <Browsing client={client} server={server} cache={makePageCache()}>
          <Page />
        </Browsing>
      </ServerImages>,
    ),
  );
  await act(async () => {
    made.warm?.item(show);
    made.warm?.library("1");
    await new Promise((done) => setTimeout(done, 20));
  });
  expect([...used].toSorted()).toEqual(["children", "details", "image", "sectionHubs"]);
  await act(async () => root.unmount());
});
