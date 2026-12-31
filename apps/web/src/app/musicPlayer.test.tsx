import { afterAll, beforeAll, expect, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { Effect } from "effect";
import { Window } from "happy-dom";
import { ClientIdentity, Endpoints } from "../client/config";
import { createWebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { clock } from "../components/ui/Scrubber";
import type { Ready } from "./catalogCache";
import { type Music, useMusic } from "./music";
import { MusicPlayer } from "./MusicPlayer";
import { openAccount } from "./openAccount";
import { useNotice } from "./useNotice";
import { alwaysThere } from "./serverWatch";

/** A book of 31 hours in one file, and where it was left. */
const book = "410";
const left = { seconds: 106_930, clock: "29:42:10" };

const page = new Window({ url: "http://127.0.0.1/", width: 390, height: 844 });
// The names browsers give to how much of a file is there.
Object.assign(page.HTMLMediaElement, {
  HAVE_NOTHING: 0,
  HAVE_METADATA: 1,
  HAVE_CURRENT_DATA: 2,
  HAVE_FUTURE_DATA: 3,
  HAVE_ENOUGH_DATA: 4,
});
/** What React and the player ask of a browser. The other tests of this process have none. */
const browser = {
  window: page,
  document: page.document,
  HTMLElement: page.HTMLElement,
  HTMLMediaElement: page.HTMLMediaElement,
  HTMLIFrameElement: page.HTMLIFrameElement,
  devicePixelRatio: 1,
  Event: page.Event,
  // It plays the file as it is.
  navigator: {
    userAgent: "",
    mediaCapabilities: { decodingInfo: () => Promise.resolve({ supported: true, smooth: true }) },
  },
  IS_REACT_ACT_ENVIRONMENT: true,
};
const before = new Map(
  Object.keys(browser).map((name) => [name, Object.getOwnPropertyDescriptor(globalThis, name)]),
);
beforeAll(() => {
  for (const [name, value] of Object.entries(browser))
    Object.defineProperty(globalThis, name, { value, configurable: true, writable: true });
});
afterAll(async () => {
  for (const [name, was] of before)
    if (was === undefined) Reflect.deleteProperty(globalThis, name);
    else Object.defineProperty(globalThis, name, was);
  await page.happyDOM.close();
});

const nothing = () => {};

/** Every report of a place that the server got. */
function listen(origin: string) {
  const heard: string[] = [];
  const server = Bun.serve({
    port: 0,
    hostname: "127.0.0.1",
    async fetch(request): Promise<Response> {
      const { pathname, search, searchParams } = new URL(request.url);
      if (pathname === "/:/timeline")
        heard.push(`${searchParams.get("state")} ${Number(searchParams.get("time")) / 1000}`);
      const headers = new Headers(request.headers);
      headers.delete("host");
      headers.set("accept-encoding", "identity");
      const { method } = request;
      const answer = await fetch(new URL(pathname + search, origin), { method, headers });
      const type = answer.headers.get("Content-Type") ?? "text/plain";
      const body = (await answer.text()).replaceAll(origin, server.url.origin);
      return new Response(body, { status: answer.status, headers: { "Content-Type": type } });
    },
  });
  return { heard, server };
}

async function until(holds: () => boolean) {
  for (let tries = 0; !holds(); tries++) {
    if (tries > 200) throw new Error("It did not happen within two seconds.");
    await Bun.sleep(10);
  }
}

test("a long book resumes in the bar where it was left, and its place is reported from there", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const emulator = startEmulator(0);
  const { heard, server } = listen(emulator.url.origin);
  const client = createWebClient({
    endpoints: Endpoints.emulator(server.url.origin),
    identity: ClientIdentity.make("music-test"),
  });
  const pin = await Effect.runPromise(client.createPin());
  await fetch(new URL(`/emulate/pins/${pin.id}/approve`, emulator.url), { method: "POST" });
  const waits = { intervalMs: 10, timeoutMs: 2000 };
  const token = await Effect.runPromise(client.waitForToken(pin.id, waits));
  const opened = await openAccount(client, token, { preferred: undefined });
  if (opened.kind !== "Opened") throw new Error("The account did not open.");
  const { ready } = opened.value;
  const { server: pms } = ready.catalog;
  const item: MediaItem = await Effect.runPromise(client.details(pms, book));
  const leftMs = left.seconds * 1000;
  const report = { ratingKey: book, key: item.key, state: "stopped", timeMs: leftMs } as const;
  await Effect.runPromise(client.timeline(pms, { ...report, durationMs: item.duration ?? 0 }));
  heard.length = 0;

  let music: Music | undefined;
  const { promise: saved, resolve: onSaved } = Promise.withResolvers<void>();
  function Page(props: { readonly ready: Ready }) {
    const playing = useMusic(props.ready, useNotice());
    music = playing;
    return (
      <MusicPlayer
        reachOf={() => alwaysThere}
        music={playing}
        isOpen={false}
        onOpen={nothing}
        onMinimize={nothing}
        onProgressSaved={onSaved}
      />
    );
  }
  const place = document.createElement("div");
  document.body.append(place);
  const root = createRoot(place);
  await act(async () => root.render(<Page ready={ready} />));
  await act(async () => music?.play(item));
  const audio = document.querySelector("audio");
  if (audio === null) throw new Error("Nothing plays.");

  // The file opens, and the browser plays it.
  let paused = true;
  Object.defineProperties(audio, {
    readyState: { get: () => 4 },
    duration: { get: () => (item.duration ?? 0) / 1000 },
    paused: { get: () => paused },
    play: {
      value: () => {
        paused = false;
        return Promise.resolve();
      },
    },
  });
  const happens = (event: string) => act(async () => void audio.dispatchEvent(new Event(event)));
  await happens("loadedmetadata");
  expect(audio.currentTime).toBe(left.seconds);
  await happens("timeupdate");
  await happens("seeked");
  expect(place.textContent).toContain(left.clock);
  await until(() => heard.length > 0);
  // Closed a little later, the server hears of that place too.
  audio.currentTime = left.seconds + 7;
  await happens("timeupdate");
  await act(async () => root.render(null));
  // The server has answered the last report, so nothing is left to happen after the test.
  await saved;
  expect(new Set(heard)).toEqual(
    new Set([`playing ${left.seconds}`, `stopped ${left.seconds + 7}`]),
  );

  await server.stop(true);
  await emulator.stop();
});

test("a time says its hours, however many", () => {
  expect([59, 3_599, 36_000, left.seconds].map(clock)).toEqual([
    "0:59",
    "59:59",
    "10:00:00",
    left.clock,
  ]);
});
