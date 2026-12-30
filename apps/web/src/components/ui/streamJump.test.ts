import { expect, spyOn, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import type { FragmentLoaderContext, Loader, LoaderCallbacks, LoaderContext } from "hls.js";
import { jumpingLoader, StreamJump } from "./streamJump";

const piece = (sn: number) => ({ sn, start: sn * 10, duration: 10 });

test("only a piece that does not come next opens the stream anew, at that piece", () => {
  const jump = StreamJump.make(956);
  const asked = [95, 96, 96, 97, 47, 48, 95, 96, 95, 0].map((sn) => jump.before(piece(sn)));
  const no = undefined;
  expect(asked).toEqual([no, no, no, no, 470.5, no, 950.5, no, 950.5, 0.5]);
});

test("a stream asked for elsewhere than it was opened goes there first", () => {
  expect(StreamJump.make(0).before(piece(30))).toBe(300.5);
  expect(StreamJump.make(0).before({ sn: 4, start: 4, duration: 0.6 })).toBe(4.3);
  expect(StreamJump.make(0).before({ sn: "initSegment", start: 0, duration: 0 })).toBeUndefined();
});

test("it is the same stream, from another place", () => {
  const url = "https://pms.test/video/:/transcode/universal/start.m3u8?session=one&offset=956";
  const there = new URL(StreamJump.url(url, 470.5));
  expect(there.searchParams.get("offset")).toBe("470.5");
  expect(there.searchParams.get("session")).toBe("one");
});

/** A loader of pieces that writes down what it and the server were asked for, in order. */
function traced(answer: () => Promise<Response>) {
  const log: string[] = [];
  const server = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(
      (url: string | URL | Request) => {
        const { pathname, searchParams } = new URL(String(url));
        const isMaster = pathname === "/start.m3u8";
        log.push(isMaster ? `open at ${searchParams.get("offset")}` : `read ${pathname}`);
        return answer();
      },
      { preconnect: () => {} },
    ),
  );
  class Base {
    readonly stats = {};
    load(context: LoaderContext) {
      log.push(`piece ${context.url}`);
    }
    abort() {
      log.push("abort");
    }
    destroy() {}
  }
  const Pieces = jumpingLoader(fromPartial<new () => Loader<LoaderContext>>(Base), {
    url: "https://pms.test/start.m3u8?offset=0",
    startSeconds: 0,
  });
  const load = (sn: number) => {
    const loader = new Pieces(fromPartial({}));
    const context: FragmentLoaderContext = fromPartial({ url: String(sn), frag: piece(sn) });
    const callbacks: LoaderCallbacks<FragmentLoaderContext> = fromPartial({});
    loader.load(context, fromPartial({}), callbacks);
    return loader;
  };
  return { log, load, restore: () => server.mockRestore() };
}

test("the server is told of the place before the piece is asked for, and a refusal does not stop it", async () => {
  const master = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\nsession/one/index.m3u8\n";
  for (const [answer, read] of [
    [() => Promise.resolve(new Response(master)), ["read /session/one/index.m3u8"]],
    [() => Promise.resolve(new Response("#EXTM3U\n#EXTINF:10,\n0.ts\n")), []],
    [() => Promise.reject(new Error("offline")), []],
  ] as const) {
    const { log, load, restore } = traced(answer);
    load(0);
    load(30);
    await Bun.sleep(5);
    restore();
    expect(log).toEqual(["piece 0", "open at 300.5", ...read, "piece 30"]);
  }
});

test("a piece given up while the stream opens is never asked for", async () => {
  const { log, load, restore } = traced(() => Promise.resolve(new Response("#EXTM3U")));
  load(30).abort();
  await Bun.sleep(5);
  restore();
  expect(log).toEqual(["open at 300.5", "abort"]);
});
