import { afterEach, beforeEach, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import type { VerifiedServer } from "../client/discovery";
import { NetworkError } from "../client/errors";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import type { PlaybackIntent } from "../client/playback";
import type { Ready } from "./catalogCache";
import type { ItemPages } from "./items";
import type { Navigation } from "./navigation";
import { home, type Page, type Stage } from "./page";
import { playing } from "./playing";

const film: MediaItem = {
  ratingKey: "10",
  key: "/library/metadata/10",
  type: "movie",
  title: "Sintel",
};
const server = fromPartial<VerifiedServer>({ machineIdentifier: "pms", local: true });
const stream: PlaybackIntent = {
  kind: "Hls",
  engine: "hls.js",
  media: "video",
  url: "http://pms/start.m3u8",
  live: false,
  startSeconds: 0,
  session: { id: "session-1", media: "video" },
};

const browser = {
  document: { createElement: () => ({ canPlayType: () => "" }), querySelector: () => null },
  window: { matchMedia: () => ({ matches: false }), innerWidth: 1440, innerHeight: 900 },
  devicePixelRatio: 1,
  navigator: { language: "en" },
};
const before = new Map(
  Object.keys(browser).map((name) => [name, Object.getOwnPropertyDescriptor(globalThis, name)]),
);
beforeEach(() => {
  for (const [name, value] of Object.entries(browser))
    Object.defineProperty(globalThis, name, { value, configurable: true, writable: true });
});
afterEach(() => {
  for (const [name, was] of before)
    if (was === undefined) Reflect.deleteProperty(globalThis, name);
    else Object.defineProperty(globalThis, name, was);
});

/** The player over a server that answers each request for a stream when told to. */
function setUp() {
  const asked: ReturnType<typeof Promise.withResolvers<PlaybackIntent>>[] = [];
  const stopped: string[] = [];
  /** The servers that were asked for a stream, and where the player was put. */
  const planned: string[] = [];
  const places: (string | undefined)[] = [];
  const stages: Stage[] = [];
  let turns = 0;
  const client = fromPartial<WebClient>({
    details: () => Effect.succeed(film),
    plan: ({ machineIdentifier }: VerifiedServer) => {
      planned.push(machineIdentifier);
      const answer = Promise.withResolvers<PlaybackIntent>();
      asked.push(answer);
      return Effect.tryPromise({
        try: () => answer.promise,
        catch: () =>
          new NetworkError({ operation: "Plan", url: "http://pms", message: "Gone.", detail: "" }),
      });
    },
    stopTranscode: (_server: VerifiedServer, { id }: { readonly id: string }) => {
      stopped.push(id);
    },
  });
  const begin = () => {
    const turn = ++turns;
    return { isOver: () => turn !== turns };
  };
  const player = playing(
    fromPartial<Ready>({ client, catalog: { server } }),
    fromPartial<Page>({ view: home, begin }),
    fromPartial<Navigation>({
      settle: (_view: unknown, stage: Stage, on?: string) => {
        stages.push(stage);
        places.push(on);
      },
      go: (_view: unknown, stage: Stage, _mode: unknown, on?: string) => {
        begin();
        places.push(on);
        stages.push(stage);
      },
    }),
    fromPartial<ItemPages>({ remember: () => {} }),
  );
  const shown = () => {
    const stage = stages.at(-1);
    if (stage?.kind !== "Playing") throw new Error("The player is not open.");
    return stage.stream;
  };
  const answered = async (count: number) => {
    while (asked.length < count) await Bun.sleep(1);
    const answer = asked[count - 1];
    if (answer === undefined) throw new Error("Nothing was asked.");
    return answer;
  };
  return { player, planned, places, shown, stopped, asked, answered, close: begin };
}

test("the player is open before the server has the stream, and asks for one only", async () => {
  const { player, shown, asked, stopped, answered } = setUp();
  const opened = player.play(film);
  expect(shown().kind).toBe("Opening");
  (await answered(1)).resolve(stream);
  await opened;
  expect(shown()).toMatchObject({ kind: "Open", planned: { intent: stream } });
  expect(asked).toHaveLength(1);
  expect(stopped).toEqual([]);
});

test("closed while the stream is made, the player leaves none on the server", async () => {
  const { player, shown, stopped, answered, close } = setUp();
  const opened = player.play(film);
  const answer = await answered(1);
  close();
  answer.resolve(stream);
  await opened;
  expect(stopped).toEqual(["session-1"]);
  expect(shown().kind).toBe("Opening");
});

test("a stream that cannot be made says so in the player, which can try again", async () => {
  const { player, shown, answered } = setUp();
  const opened = player.play(film);
  (await answered(1)).reject(new Error("offline"));
  await opened;
  const failed = shown();
  if (failed.kind !== "Failed") throw new Error("It did not fail.");
  expect(failed.problem.text).toStartWith("Sintel could not start.");
  const again = failed.retry();
  (await answered(2)).resolve(stream);
  await again;
  expect(shown().kind).toBe("Open");
});

test("a title of another server than the page's plays from there, and so does its address", async () => {
  const { player, planned, places, answered } = setUp();
  const cabin = fromPartial<VerifiedServer>({ machineIdentifier: "cabin", local: true });
  const opened = player.play(film, "Resume", cabin);
  (await answered(1)).resolve(stream);
  await opened;
  expect(planned).toEqual(["cabin"]);
  expect(places).toEqual(["cabin", "cabin"]);
});
