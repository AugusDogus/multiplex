import { afterEach, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import type { Root } from "react-dom/client";
import type { VerifiedServer } from "../client/discovery";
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
  /** Each move is saved when the test says so. */
  const moves: (() => void)[] = [];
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
      Effect.promise(
        () =>
          new Promise<void>((done) => {
            moves.push(() => {
              now.items = [...step.items];
              done();
            });
          }),
      ),
  });
  return { now, moves, client };
}

let root: Root | undefined;
afterEach(async () => {
  const { act } = await import("react");
  await act(async () => root?.unmount());
  root = undefined;
});

const text = () => document.body.textContent ?? "";

const films = () => [...text().matchAll(/Film \d/g)].map(([title]) => title);

/** The Playlists tab of a library and the page of its one playlist, over one cache. */
async function open() {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const drawn = createRoot(document.body.appendChild(document.createElement("div")));
  root = drawn;
  const { now, moves, client } = haus();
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
  return { act, cache, now, moves, show, press };
}

test("a renamed playlist has its new name in the list on the way back", async () => {
  const { act, now, show, press } = await open();
  await press("Edit");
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
  const { act, cache, moves, show, press } = await open();
  expect(films()).toEqual(["Film 1", "Film 2"]);
  await press("Edit");
  await press("Move Film 1 down");
  await show("Tab");
  // Everything is read again meanwhile, from a server that still has the old order.
  await act(async () => cache.expire());
  await show("Playlist");
  expect(films()).toEqual(["Film 2", "Film 1"]);
  await act(async () => moves[0]?.());
  expect(films()).toEqual(["Film 2", "Film 1"]);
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
