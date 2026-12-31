import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect, Result } from "effect";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { Quality } from "../client/playback";
import { Arbiter } from "../client/syncplay/arbiter";
import type { SyncPlayEvent, SyncPlaySession } from "../client/syncplay/session";
import type { Room, RoomInput } from "../client/together";
import { type Here, roomHere } from "./roomHere";
import { testPage } from "./testPage";
import { type Planned, type Resume, useProgress } from "./Watch";
import type { Notices } from "./useNotice";
import { alwaysThere } from "./serverWatch";

testPage();

const item: MediaItem = fromPartial({
  ratingKey: "101",
  key: "/library/metadata/101",
  type: "movie",
  title: "Heat",
  duration: 6_000_000,
});
const room: Room = { id: "r1", title: "Heat", createdBy: 1, users: [{ id: 1, title: "Augie" }] };
const planned: Planned = {
  item,
  intent: fromPartial({ kind: "Direct", media: "video", url: "http://127.0.0.1/a.mp4" }),
  prefs: { quality: Quality.original, tracks: { kind: "ServerDefault" } },
};
const session = fromPartial<Parameters<typeof roomHere>[1]>({ user: { id: 1, title: "Augie" } });
const server = fromPartial<Parameters<typeof roomHere>[2]>({ machineIdentifier: "pms" });
const offline = { message: "The server does not answer.", detail: "HTTP 503" };

/** A seat that keeps what it was told, as `paused@position`. */
function seatIn(told: string[]) {
  let state = Arbiter.initial("me", 0);
  const listeners = new Set<(event: SyncPlayEvent) => void>();
  const tell = (event: Parameters<typeof Arbiter.step>[1]) =>
    Effect.sync(() => {
      const step = Arbiter.step(state, event);
      state = step.state;
      told.push(`${state.paused ? "paused" : "playing"}@${state.positionMs}`);
      for (const listener of listeners) listener({ kind: "Playback", step, setBy: "me" });
    });
  const sync: SyncPlaySession = fromPartial({
    username: () => "me",
    seats: () => new Map(),
    state: () => state,
    hasAuthoritativeState: () => state.commandId > 0,
    isOpen: () => true,
    subscribe: (listener: (event: SyncPlayEvent) => void) => {
      listeners.add(listener);
      return () => listeners.delete(listener);
    },
    setPaused: (paused: boolean, positionMs: number) =>
      tell({ kind: "local_playstate", nowMs: Date.now(), paused, positionMs }),
    seek: (positionMs: number) => tell({ kind: "local_seek", nowMs: Date.now(), positionMs }),
    setReady: () => Effect.void,
    close: () => void told.push("closed"),
  });
  return sync;
}

/** Asks for a room while the title plays on at `places`, one after another. */
async function ask(
  fails: "Nothing" | "Room" | "Seat" | "Stream",
  ...places: (Resume | undefined)[]
) {
  const did: string[] = [];
  const asked: RoomInput[] = [];
  const client: WebClient = fromPartial({
    rooms: {
      create: (_: unknown, input: RoomInput) => {
        asked.push(input);
        return fails === "Room" ? Effect.fail(offline) : Effect.succeed(room);
      },
      leave: (_: unknown, id: string) => Effect.sync(() => void did.push(`left ${id}`)),
    },
    syncplay: () => (fails === "Seat" ? Effect.fail(offline) : Effect.succeed(seatIn(did))),
  });
  const here: Here = {
    item,
    users: [2, 3],
    place: () => (places.length > 1 ? places.shift() : places[0]),
    plan: (atSeconds) => {
      did.push(`planned from ${atSeconds}`);
      return fails === "Stream" ? Effect.fail(offline) : Effect.succeed(planned);
    },
    handOver: () => void did.push("handed over"),
  };
  return { result: await roomHere(client, session, server, here), did, asked };
}

test("a title that plays goes on in its room from where it is by then", async () => {
  const { result, did, asked } = await ask(
    "Nothing",
    { atSeconds: 300, autoplay: true },
    { atSeconds: 301, autoplay: true },
  );
  expect(asked).toEqual([
    {
      title: "Heat",
      sourceUri: "server://pms/com.plexapp.plugins.library/library/metadata/101",
      users: [2, 3],
    },
  ]);
  expect(did).toEqual(["planned from 300", "handed over"]);
  expect(result && Result.isSuccess(result) ? result.success.goesOn : undefined).toEqual({
    planned,
    resume: { atSeconds: 301, autoplay: true },
  });
});

test("a room that cannot be used is taken back, and it says why", async () => {
  const at: Resume = { atSeconds: 300, autoplay: true };
  for (const [fails, undone] of [
    ["Room", []],
    ["Seat", ["left r1"]],
    ["Stream", ["planned from 300", "closed", "left r1"]],
  ] as const) {
    // oxlint-disable-next-line no-await-in-loop
    const { result, did } = await ask(fails, at);
    expect(did, fails).toEqual([...undone]);
    expect(result && Result.isFailure(result) ? result.failure.text : "").toStartWith(
      "The room was not created",
    );
  }
});

test("whoever closed the player meanwhile is not taken into the room", async () => {
  const { result, did } = await ask("Nothing", { atSeconds: 300, autoplay: true }, undefined);
  expect(result).toBeUndefined();
  expect(did).toEqual(["planned from 300", "closed", "left r1"]);
});

test("the player that hands over does not say that the title stopped, which would end the room's stream", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const notices = fromPartial<Notices>({ settle: () => {}, remind: () => {} });
  for (const [handsOver, said] of [
    [false, ["playing", "stopped"]],
    [true, ["playing"]],
  ] as const) {
    const told: string[] = [];
    const client: WebClient = fromPartial({
      timeline: (_: unknown, report: { readonly state: string }) =>
        Effect.sync(() => void told.push(report.state)),
    });
    const Player = () => {
      const progress = useProgress(client, server, item, notices);
      return (
        <button
          onClick={() => {
            progress.onSample(
              fromPartial({
                kind: "Tick",
                paused: false,
                positionMs: 300_000,
                durationMs: 6_000_000,
              }),
            );
            if (handsOver) progress.handOver();
          }}
        />
      );
    };
    const place = document.body.appendChild(document.createElement("div"));
    const root = createRoot(place);
    /* oxlint-disable no-await-in-loop */
    await act(async () => root.render(<Player />));
    await act(async () => place.querySelector("button")?.click());
    await act(async () => root.unmount());
    await Bun.sleep(5);
    /* oxlint-enable no-await-in-loop */
    expect(told).toEqual([...said]);
  }
});

test("the room hears where it is once the player can go on, and no lobby shows", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const { TogetherSession } = await import("./Watch");
  Object.defineProperty(document, "fullscreenElement", { value: null, configurable: true });
  for (const autoplay of [true, false]) {
    const told: string[] = [];
    const host = document.body.appendChild(document.createElement("div"));
    const root = createRoot(host);
    // oxlint-disable-next-line no-await-in-loop
    await act(() =>
      root.render(
        <TogetherSession
          reach={alwaysThere}
          client={fromPartial({
            timeline: () => Effect.void,
            friends: () => Effect.succeed([]),
            stopTranscode: () => Effect.void,
          })}
          server={server}
          session={session}
          room={room}
          sync={seatIn(told)}
          item={item}
          probe={{ current: () => undefined }}
          goesOn={{ planned, resume: { atSeconds: 300, autoplay } }}
          onOpenNext={() => Promise.resolve(undefined)}
          onLeave={() => {}}
          onProgressSaved={() => {}}
        />,
      ),
    );
    expect(host.querySelector('[data-phase="lobby"]')).toBeNull();
    const video = host.querySelector("video");
    if (video === null) throw new Error("no player");
    expect(told).toEqual([]);
    const loaded = { readyState: 4, duration: 6_000, currentTime: 300 };
    for (const [name, value] of Object.entries(loaded))
      Object.defineProperty(video, name, { value, configurable: true, writable: true });
    // oxlint-disable-next-line no-await-in-loop
    await act(() => video.dispatchEvent(new Event("canplaythrough")));
    expect(told).toEqual([`${autoplay ? "playing" : "paused"}@300000`]);
    // It is told once. From then on the room decides.
    // oxlint-disable-next-line no-await-in-loop
    await act(() => video.dispatchEvent(new Event("canplaythrough")));
    expect(told).toHaveLength(1);
    expect(host.querySelector('[data-phase="lobby"]')).toBeNull();
    // oxlint-disable-next-line no-await-in-loop
    await act(() => root.unmount());
  }
});
