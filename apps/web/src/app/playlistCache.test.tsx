import { afterAll, afterEach, beforeAll, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect, Result } from "effect";
import type { Root } from "react-dom/client";
import type { VerifiedServer } from "../client/discovery";
import { NetworkError } from "../client/errors";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import type { Playlist, PlaylistStep } from "../client/playlists";
import { LibraryView } from "./LibraryView";
import { makePageCache } from "./pageCache";
import { PlaylistPage } from "./PlaylistPage";
import { testPage } from "./testPage";
import { Browsing } from "./warm";

testPage();

const server: VerifiedServer = {
  name: "Haus",
  machineIdentifier: "haus",
  uri: "https://haus.example:32400",
  accessToken: "token",
  local: true,
  relay: false,
};
const film = (ratingKey: string, playlistItemID: number): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title: `Film ${ratingKey}`,
  playlistItemID,
});
const friday: Playlist = {
  ratingKey: "801",
  key: "/playlists/801/items",
  title: "Friday",
  playlistType: "video",
  leafCount: 2,
};

/** A server with one playlist. Once `isSilent`, it answers no question, so what shows was kept. */
function haus() {
  const now = { playlists: [friday], items: [film("1", 11), film("2", 12)], isSilent: false };
  /** Each edit is saved, or refused, when the test says so. */
  const edits: { readonly save: () => void; readonly refuse: () => void }[] = [];
  const edit = (items: () => MediaItem[]) =>
    Effect.promise(
      () =>
        new Promise<Result.Result<void, NetworkError>>((done) => {
          edits.push({
            save: () => {
              now.items = items();
              done(Result.succeed(undefined));
            },
            refuse: () =>
              done(
                Result.fail(
                  new NetworkError({
                    operation: "Edit the playlist",
                    url: server.uri,
                    message: "Haus did not answer.",
                    detail: "",
                  }),
                ),
              ),
          });
        }),
    ).pipe(Effect.flatMap(Effect.fromResult));
  const say = <A,>(answer: () => A): Effect.Effect<A> =>
    Effect.suspend(() => (now.isSilent ? Effect.never : Effect.succeed(answer())));
  const client = fromPartial<WebClient>({
    playlists: () => say(() => now.playlists),
    playlist: () => say(() => now.playlists[0] ?? friday),
    playlistItems: () => say(() => now.items),
    renamePlaylist: (_: unknown, playlist: Playlist, title: string) =>
      Effect.sync(() => {
        now.playlists = [{ ...playlist, title }];
      }),
    deletePlaylist: () =>
      Effect.sync(() => {
        now.playlists = [];
      }),
    movePlaylistItem: (_: unknown, _playlist: Playlist, step: PlaylistStep) =>
      edit(() => [...step.items]),
  });
  return { now, edits, client };
}

// Nothing is laid out here, so every row counts as in view.
const observer = globalThis.IntersectionObserver;
beforeAll(() => Object.assign(globalThis, { IntersectionObserver: undefined }));
afterAll(() => Object.assign(globalThis, { IntersectionObserver: observer }));

let root: Root | undefined;
afterEach(async () => {
  const { act } = await import("react");
  await act(async () => root?.unmount());
  root = undefined;
});

const text = () => document.body.textContent ?? "";

/** In their order on the page, each by the link to it. */
const films = () =>
  [...document.querySelectorAll("ol a")].map(({ textContent }) => textContent ?? "");

/** The Playlists tab of a library and the page of its one playlist, over one cache. */
async function open() {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const drawn = createRoot(document.body.appendChild(document.createElement("div")));
  root = drawn;
  const { now, edits, client } = haus();
  /** What the page says of the edits, the latest last. */
  const said: (string | undefined)[] = [];
  const cache = makePageCache();
  const actions = { client, onSelect: () => {}, onOpenPlaylist: () => {} };
  const show = (page: "Tab" | "Playlist" | "Other") =>
    act(async () =>
      drawn.render(
        <Browsing client={client} server={server} cache={cache}>
          {page === "Tab" ? (
            <LibraryView
              {...actions}
              catalog={{
                server,
                libraries: [
                  {
                    kind: "movies",
                    section: { key: "1", type: "movie", title: "Films" },
                    items: [film("1", 11)],
                  },
                ],
                channels: [],
                continueWatching: [],
                hubs: [],
                pinned: [],
              }}
              route={{ kind: "Section", sectionKey: "1", pivot: "playlists" }}
              onRoute={() => {}}
              onOpenHub={() => {}}
              onOpenCollection={() => {}}
              onTune={() => {}}
            />
          ) : page === "Playlist" ? (
            <PlaylistPage
              {...actions}
              server={server}
              ratingKey="801"
              title="Friday"
              onBack={() => {}}
              onDeleted={() => {}}
              onRenamed={() => {}}
              onEdited={(problem) => said.push(problem?.text)}
              onLoaded={() => {}}
            />
          ) : null}
        </Browsing>,
      ),
    );
  const press = (name: string) =>
    act(async () => {
      const button = [...document.querySelectorAll("button")].find(
        (b) => (b.getAttribute("aria-label") ?? b.textContent) === name,
      );
      if (button === undefined) throw new Error(`There is no button "${name}".`);
      button.click();
    });
  await show("Tab");
  await show("Playlist");
  const moveByKey = (title: string, key: string) =>
    act(async () => {
      const handle = document.querySelector(`[aria-label="Move ${title}"]`);
      if (!(handle instanceof HTMLElement)) throw new Error(`${title} has no handle.`);
      handle.focus();
      handle.dispatchEvent(new KeyboardEvent("keydown", { key, bubbles: true, cancelable: true }));
    });
  return { act, cache, now, edits, said, show, press, moveByKey };
}

test("a renamed playlist has its new name in the list on the way back", async () => {
  const { act, now, show, press } = await open();
  await press("Rename");
  await act(async () => {
    const field = document.querySelector("input");
    if (field === null) throw new Error("There is no field for the name.");
    // React only hears of a value that was set past its own setter.
    Object.getOwnPropertyDescriptor(Object.getPrototypeOf(field), "value")?.set?.call(
      field,
      "Saturday",
    );
    field.dispatchEvent(new Event("input", { bubbles: true }));
  });
  now.isSilent = true;
  await act(async () => {
    document
      .querySelector("form")
      ?.dispatchEvent(new Event("submit", { bubbles: true, cancelable: true }));
  });
  expect(document.querySelector("h1")?.textContent).toBe("Saturday");
  await show("Tab");
  expect(text()).toContain("Saturday");
  expect(text()).not.toContain("Friday");
  await show("Playlist");
  expect(document.querySelector("h1")?.textContent).toBe("Saturday");
});

test("a deleted playlist is not in the list on the way back", async () => {
  const { now, show, press } = await open();
  await press("Delete playlist");
  await press('Delete "Friday"');
  now.isSilent = true;
  await show("Tab");
  expect(text()).not.toContain("Friday");
  expect(text()).toContain("No playlists for Films yet.");
  // Forward leads to its page again, which must not show what was in it.
  await show("Playlist");
  expect(text()).not.toContain("Film 1");
});

test("a playlist in a new order keeps it for whoever comes back before it is saved", async () => {
  const { act, cache, edits, show, moveByKey } = await open();
  expect(films()).toEqual(["Film 1", "Film 2"]);
  await moveByKey("Film 1", "ArrowDown");
  // The keyboard stays on the one that it moves.
  expect(document.activeElement?.getAttribute("aria-label")).toBe("Move Film 1");
  expect(document.querySelector("[role=status]")?.textContent).toBe("Film 1 is now 2 of 2.");
  await show("Tab");
  // Everything is read again meanwhile, from a server that still has the old order.
  await act(async () => cache.expire());
  await show("Playlist");
  expect(films()).toEqual(["Film 2", "Film 1"]);
  await act(async () => edits[0]?.save());
  expect(films()).toEqual(["Film 2", "Film 1"]);
});

test("a refused move goes back to the last order that was saved, although nothing can be read", async () => {
  const { act, now, edits, said, moveByKey } = await open();
  await moveByKey("Film 2", "ArrowUp");
  await moveByKey("Film 2", "ArrowDown");
  await moveByKey("Film 1", "End");
  expect(films()).toEqual(["Film 2", "Film 1"]);
  // One is sent after the other, and the last not at all.
  expect(edits).toHaveLength(1);
  await act(async () => edits[0]?.save());
  expect(edits).toHaveLength(2);
  now.isSilent = true;
  await act(async () => edits[1]?.refuse());
  expect(edits).toHaveLength(2);
  expect(films()).toEqual(["Film 2", "Film 1"]);
  expect(said.at(-1)).toBe("Film 2 was not moved, and is back in its place. Haus did not answer.");
});

test("a title is taken out at once, and is back in its place when the server refuses", async () => {
  const { act, cache, now, show } = await open();
  const others = [film("2", 12)];
  const takeOut = async (answer: Result.Result<void, string>) => {
    const { promise: sent, resolve } = Promise.withResolvers<Result.Result<void, string>>();
    await act(async () => void cache.editPlaylist("801", others, () => sent));
    expect(films()).toEqual(["Film 2"]);
    now.isSilent = true;
    await act(async () => resolve(answer));
    now.isSilent = false;
  };
  await takeOut(Result.fail("Haus did not answer."));
  expect(films()).toEqual(["Film 1", "Film 2"]);
  await takeOut(Result.succeed(undefined));
  expect(films()).toEqual(["Film 2"]);
  now.isSilent = true;
  await show("Tab");
  expect(text()).toContain("1 item");
});

test("a playlist that something was added to is not shown without it", async () => {
  const { act, cache, now, show } = await open();
  await show("Other");
  now.items = [...now.items, film("3", 13)];
  now.playlists = [{ ...friday, leafCount: 3 }];
  now.isSilent = true;
  await act(async () => cache.playlistFilled("801"));
  await show("Playlist");
  expect(films()).toEqual([]);
  await show("Tab");
  expect(text()).not.toContain("2 items");
  now.isSilent = false;
  await show("Other");
  await act(async () => cache.expire());
  await show("Playlist");
  expect(films()).toEqual(["Film 1", "Film 2", "Film 3"]);
});
