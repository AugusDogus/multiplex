import { expect, spyOn, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import type { FragmentLoaderContext, Loader, LoaderCallbacks, LoaderContext } from "hls.js";
import { HiddenAnswer, jumpingLoader, StreamJump } from "./streamJump";

const piece = (sn: number) => ({ sn, start: sn * 10, duration: 10 });

test("only a piece that does not come next has the stream opened anew", () => {
  const jump = StreamJump.make(956);
  const asked = [95, 96, 96, 97, 47, 47, 95].map((sn) => jump.numberOf(piece(sn)));
  const no = undefined;
  expect(asked).toEqual([95, 96, 96, 97, no, no, no]);
  expect(StreamJump.make(0).numberOf(piece(30))).toBeUndefined();
});

test("after that the pieces have the numbers that the server gave them", () => {
  const jump = StreamJump.make(0);
  jump.opened(135, 134);
  expect([135, 136, 137].map((sn) => jump.numberOf(piece(sn)))).toEqual([134, 135, 136]);
  expect(jump.numberOf(piece(136))).toBeUndefined();
});

test("a stream is opened at the moment that is wanted, or else in the piece that is", () => {
  expect(StreamJump.moment(piece(30), 306.8)).toBe(306.8);
  expect(StreamJump.moment(piece(30), 12)).toBe(300.5);
  expect(StreamJump.moment({ sn: 4, start: 4, duration: 0.6 }, 12)).toBe(4.3);
});

test("the server's playlist says which piece has a moment in it", () => {
  const playlist = "#EXTM3U\n#EXTINF:10, nodesc\n00000.ts\n#EXTINF:9.5,\n00001.ts\n";
  const found = [0, 9.9, 10, 19.4, 19.5].map((at) => StreamJump.numberAt(playlist, at));
  expect(found).toEqual([0, 0, 1, 1, undefined]);
  expect(StreamJump.numberAt(`#EXT-X-MEDIA-SEQUENCE:7\n${playlist}`, 10)).toBe(8);
});

test("a piece is addressed by the server's number", () => {
  const url = "https://pms.test/session/1/base/00135.ts?X-Plex-Token=t";
  expect(StreamJump.addressOf(url, 135, 134)).toBe(url.replace("00135", "00134"));
  expect(StreamJump.addressOf(url, 135, 135)).toBe(url);
  expect(StreamJump.addressOf("https://pms.test/piece-135.ts", 135, 134)).toBeUndefined();
});

test("it is the same stream, from another place", () => {
  const url = "https://pms.test/video/:/transcode/universal/start.m3u8?session=one&offset=956";
  const there = new URL(StreamJump.url(url, 470.5));
  expect(there.searchParams.get("offset")).toBe("470.5");
  expect(there.searchParams.get("session")).toBe("one");
});

/** A loader of pieces that writes down what it and the server were asked for, in order. */
function traced(answer: () => Promise<Response>, renewal = { isDue: false }) {
  const log: string[] = [];
  const server = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(
      (url: string | URL | Request) => {
        const { pathname, searchParams } = new URL(String(url));
        const step = { "/start.m3u8": "open", "/decision": "decide" }[pathname];
        log.push(
          step === undefined ? `read ${pathname}` : `${step} at ${searchParams.get("offset")}`,
        );
        return answer();
      },
      { preconnect: () => {} },
    ),
  );
  class Base {
    readonly stats = {};
    load(context: LoaderContext) {
      log.push(`piece ${Number(/(\d+)\.ts$/.exec(context.url)?.[1])}`);
    }
    abort() {
      log.push("abort");
    }
    destroy() {}
  }
  const Pieces = jumpingLoader(fromPartial<new () => Loader<LoaderContext>>(Base), {
    url: "https://pms.test/start.m3u8?offset=0",
    startSeconds: 0,
    wantedSeconds: () => 306.8,
    renewal,
  });
  const load = (sn: number) => {
    const loader = new Pieces(fromPartial({}));
    const context: FragmentLoaderContext = fromPartial({
      url: `https://pms.test/${String(sn).padStart(5, "0")}.ts`,
      frag: piece(sn),
    });
    const callbacks: LoaderCallbacks<FragmentLoaderContext> = fromPartial({});
    loader.load(context, fromPartial({}), callbacks);
    return loader;
  };
  return { log, load, restore: () => server.mockRestore() };
}

const refused = () => Promise.reject(new Error("offline"));

test("the server is told of the moment before the piece is asked for, and a refusal does not stop it", async () => {
  const master = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\nsession/one/index.m3u8\n";
  // Pieces of 10.5 s: the moment is in the one before that which hls.js asks for.
  const playlist = `#EXTM3U\n${"#EXTINF:10.5,\n0.ts\n".repeat(40)}`;
  for (const [answers, read, sn] of [
    [[master, playlist], ["read /session/one/index.m3u8"], 29],
    [[playlist], [], 29],
    [[], [], 30],
  ] as const) {
    const left = [...answers];
    const { log, load, restore } = traced(() => {
      const answer = left.shift();
      return answer === undefined ? refused() : Promise.resolve(new Response(answer));
    });
    load(0);
    load(30);
    await Bun.sleep(5);
    restore();
    expect(log).toEqual(["piece 0", "open at 306.8", ...read, `piece ${sn}`]);
  }
});

test("a piece given up while the stream opens is never asked for", async () => {
  const { log, load, restore } = traced(() => Promise.resolve(new Response("#EXTM3U")));
  load(30).abort();
  await Bun.sleep(5);
  restore();
  expect(log).toEqual(["open at 306.8", "abort"]);
});

test("a stream that the server has forgotten is decided on anew before its next piece", async () => {
  const renewal = { isDue: false };
  const { log, load, restore } = traced(refused, renewal);
  load(0);
  renewal.isDue = true;
  load(1);
  await Bun.sleep(5);
  restore();
  expect(log).toEqual(["piece 0", "decide at 10.5", "piece 1"]);
});

test("an answer that the browser hides is told from a network that is gone", async () => {
  const signal = new AbortController().signal;
  /** How the browser settles a request that may read the answer, and one that may not. */
  const ask = async (cors: boolean, noCors: boolean) => {
    const server = spyOn(globalThis, "fetch").mockImplementation(
      Object.assign(
        (_: unknown, init?: RequestInit) =>
          (init?.mode === "no-cors" ? noCors : cors) ? Promise.resolve(new Response()) : refused(),
        { preconnect: () => {} },
      ),
    );
    const isHidden = await HiddenAnswer.is("https://pms.test/00094.ts", signal);
    server.mockRestore();
    return isHidden;
  };
  expect(await ask(false, true)).toBe(true);
  expect(await ask(false, false)).toBe(false);
  // It was lost on its way, and is there now.
  expect(await ask(true, true)).toBe(false);
});
