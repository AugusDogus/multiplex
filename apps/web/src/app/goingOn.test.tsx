import { afterEach, describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect, Result } from "effect";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { Arbiter } from "../client/syncplay/arbiter";
import type { SyncPlaySession } from "../client/syncplay/session";
import { type Room, Together } from "../client/together";
import { isGoingOn, type OpenNext, useGoingOn } from "./goingOn";
import { testPage } from "./testPage";

testPage();

const name = (id: number) =>
  JSON.stringify({ userID: String(id), deviceIdentifier: `d${id}`, deviceName: "Multiplex Web" });
const next: MediaItem = fromPartial({
  ratingKey: "204",
  key: "/library/metadata/204",
  type: "episode",
  title: "The second one",
});
const room: Room = { id: "now", title: "The first one", createdBy: 1, users: [] };
const made: Room = {
  id: "next",
  title: next.title,
  createdBy: 2,
  sourceUri: Together.sourceUri("pms", next.key),
  users: [],
};

const cleanups: (() => Promise<void>)[] = [];
afterEach(async () => {
  for (const cleanup of cleanups.splice(0))
    // oxlint-disable-next-line no-await-in-loop
    await cleanup();
});

/** A seat in the room, in its player or in the lobby, while others may have gone on. */
async function seat() {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  let rooms: readonly Room[] = [];
  const opened: { readonly why: string; readonly signal: AbortSignal }[] = [];
  const answer = Promise.withResolvers<Awaited<ReturnType<OpenNext>>>();
  const entered: string[] = [];
  const client: WebClient = fromPartial({
    rooms: { list: () => Effect.sync(() => rooms), leave: () => Effect.void },
  });
  const sync: SyncPlaySession = fromPartial({
    username: () => name(1),
    seats: () => new Map([1, 2].map((id) => [name(id), { username: name(id), isReady: true }])),
    state: () => Arbiter.initial(name(1), 0),
    hasAuthoritativeState: () => true,
  });
  const fixed = {
    client,
    session: fromPartial<Parameters<typeof useGoingOn>[0]["session"]>({ user: { id: 1 } }),
    server: fromPartial<Parameters<typeof useGoingOn>[0]["server"]>({ machineIdentifier: "pms" }),
    notices: fromPartial<Parameters<typeof useGoingOn>[0]["notices"]>({
      settle: () => {},
      say: () => {},
    }),
  };
  const open: OpenNext = (_next, why, signal) => {
    opened.push({ why, signal });
    return answer.promise;
  };
  const seen: { current?: ReturnType<typeof useGoingOn> } = {};
  function Page(props: { readonly isShown: boolean; readonly seated: number }) {
    seen.current = useGoingOn({
      ...fixed,
      ...props,
      room,
      sync,
      next,
      durationMs: 120_000,
      autoPlay: true,
      open,
      enter: () => entered.push("entered"),
    });
    return null;
  }
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  cleanups.push(async () => act(() => root.unmount()));
  const settle = (ms = 20) => act(() => Bun.sleep(ms));
  return {
    opened,
    entered,
    settle,
    now: () => {
      if (!seen.current) throw new Error("not drawn");
      return seen.current;
    },
    act: (what: () => void) => act(what),
    show: async (isShown: boolean, seated: number) => {
      await act(() => root.render(<Page isShown={isShown} seated={seated} />));
      await settle();
    },
    goOn: () => {
      rooms = [made];
    },
    answer: () =>
      answer.resolve(
        Result.succeed(() => {
          entered.push("went");
        }),
      ),
  };
}

describe("when the others go on", () => {
  test("a viewer in the lobby is told, and goes along only when asked to", async () => {
    const viewer = await seat();
    await viewer.show(false, 2);
    expect(viewer.now().haveGoneOn).toBe(false);

    viewer.goOn();
    await viewer.show(false, 1);
    expect(viewer.now().haveGoneOn).toBe(true);
    await viewer.settle(1_700);
    expect(viewer.opened).toEqual([]);

    await viewer.act(() => void viewer.now().goOn("Asked"));
    expect(viewer.opened.map(({ why }) => why)).toEqual(["Asked"]);
  });

  test("a viewer who is offered the next episode goes along, and in the lobby no more", async () => {
    const viewer = await seat();
    await viewer.show(true, 2);
    await viewer.act(() => viewer.now().card.onOffered(true));
    viewer.goOn();
    await viewer.settle(1_700);
    expect(viewer.opened.map(({ why }) => why)).toEqual(["Due"]);

    // Closing the player calls it off, however far it got.
    await viewer.act(() => viewer.now().cancel());
    await viewer.show(false, 2);
    expect(viewer.opened[0]?.signal.aborted).toBe(true);
    expect(viewer.now().isOpening).toBe(false);
    await viewer.settle(1_700);
    expect(viewer.opened).toHaveLength(1);
  });

  test("one press opens it once", async () => {
    const viewer = await seat();
    await viewer.show(true, 2);
    await viewer.act(() => {
      void viewer.now().goOn("Asked");
      void viewer.now().goOn("Due");
    });
    expect(viewer.opened).toHaveLength(1);
    viewer.answer();
    await viewer.settle();
    expect(viewer.entered).toEqual(["entered"]);
  });
});

describe("while people go on", () => {
  const playing = { ...Arbiter.initial("me", 0), paused: false };
  const card = { title: "The second one", onPlay: () => {} };

  test("is from when the next episode is offered, past the end", () => {
    const at = (nowMs: number, upNext: typeof card | undefined = card) =>
      isGoingOn(playing, upNext, 120_000, undefined, nowMs);
    expect([114_000, 115_000, 130_000].map((nowMs) => at(nowMs))).toEqual([false, true, true]);
    expect(isGoingOn(playing, { ...card, fromMs: 90_000 }, 120_000, undefined, 90_000)).toBe(true);
    // Nothing follows a film.
    expect(isGoingOn(playing, undefined, 120_000, undefined, 130_000)).toBe(false);
  });

  test("and until all had time to come", () => {
    expect(isGoingOn(playing, card, 120_000, 1_000, 10_000)).toBe(true);
    expect(isGoingOn(playing, card, 120_000, 1_000, 20_000)).toBe(false);
  });
});
