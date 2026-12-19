import { describe, expect, test } from "bun:test";
import { Glob } from "bun";
import { renderToStaticMarkup } from "react-dom/server";
import type { PlaybackIntent } from "../../client/playback";
import { FocusMemory, ShelfNav } from "./focus";
import {
  DriftStatus,
  Hero,
  MultiplexLimits,
  MultiplexLogo,
  multiplexLogoPath,
  ReactionBursts,
  Room,
  type RoomProps,
  type SeatView,
  Sheet,
  Shelf,
  ShelfFocusProvider,
  Tile,
  Transport,
  type TransportProps,
} from "./index";

const noop = () => {};
const seats: readonly SeatView[] = [
  { name: "alice", host: true, you: true, ready: true },
  { name: "bob", host: false, you: false, ready: null },
];

describe("MultiplexLogo", () => {
  test("draws the exact looped-square mark in currentColor", () => {
    const html = renderToStaticMarkup(<MultiplexLogo label="Multiplex" />);
    expect(multiplexLogoPath).toBe(
      "M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3",
    );
    expect(html).toContain('viewBox="0 0 24 24"');
    expect(html).toContain('stroke="currentColor"');
    expect(html).toContain(`d="${multiplexLogoPath}"`);
    expect(html).toContain('role="img"');
    expect(html).toContain('aria-label="Multiplex"');
    expect(renderToStaticMarkup(<MultiplexLogo />)).toContain('aria-hidden="true"');
  });
});

describe("Tile", () => {
  test("shapes, progress, channel badge and seat slot", () => {
    const poster = renderToStaticMarkup(
      <Tile
        shape={{ kind: "poster" }}
        title="First Light"
        subtitle="2024"
        progress={0.25}
        onSelect={noop}
      />,
    );
    expect(poster).toContain('data-shape="poster"');
    expect(poster).toContain('aria-label="First Light, 2024"');
    expect(poster).toContain('aria-valuenow="25"');

    const channel = renderToStaticMarkup(
      <Tile
        shape={{ kind: "channel", badge: "1", live: true }}
        title="Multiplex TV"
        seats={<span data-testid="dots" />}
        onSelect={noop}
      />,
    );
    expect(channel).toContain('data-shape="channel"');
    expect(channel).toContain('class="mpx-tile__badge" data-live="true"');
    expect(channel).toContain('data-testid="dots"');
    expect(channel).not.toContain("progressbar");
  });
});

describe("Shelf", () => {
  const items = ["a", "b", "c"];
  const render = (memory: FocusMemory) =>
    renderToStaticMarkup(
      <ShelfFocusProvider value={memory}>
        <Shelf
          id="movies"
          title="Movies"
          items={items}
          itemKey={(i) => i}
          renderTile={(i, nav) => (
            <Tile shape={{ kind: "poster" }} title={i} onSelect={noop} {...nav} />
          )}
        />
      </ShelfFocusProvider>,
    );

  test("one roving tab stop, restored from focus memory", () => {
    const fresh = render(FocusMemory.create());
    expect(fresh.match(/tabindex="0"/g)).toHaveLength(1);
    expect(fresh).toMatch(/data-index="0" tabindex="0"/);
    const memory = FocusMemory.create();
    memory.set("movies", 2);
    expect(render(memory)).toMatch(/data-index="2" tabindex="0"/);
  });

  test("arrow keys clamp within a shelf and step across shelves", () => {
    expect(ShelfNav.within(0, "ArrowLeft", 3)).toBeUndefined();
    expect(ShelfNav.within(0, "ArrowRight", 3)).toBe(1);
    expect(ShelfNav.within(2, "ArrowRight", 3)).toBeUndefined();
    expect(ShelfNav.within(1, "End", 3)).toBe(2);
    expect(ShelfNav.within(2, "Home", 3)).toBe(0);
    expect(ShelfNav.across(["a", "b", "c"], "b", "ArrowUp")).toBe("a");
    expect(ShelfNav.across(["a", "b", "c"], "b", "ArrowDown")).toBe("c");
    expect(ShelfNav.across(["a", "b", "c"], "c", "ArrowDown")).toBeUndefined();
  });
});

test("Hero renders key-colour wash, two actions and active seats", () => {
  const html = renderToStaticMarkup(
    <Hero
      title="First Light"
      keyColor="rgb(1 2 3)"
      primary={{ label: "Play", onPress: noop }}
      secondary={{ label: "Watch Together", onPress: noop }}
      seats={seats}
    />,
  );
  expect(html).toContain("--hero-key:rgb(1 2 3)");
  expect(html.match(/class="mpx-button"/g)).toHaveLength(2);
  expect(html).toContain("2 watching together");
});

test("Sheet only renders its panel while open", () => {
  const closed = renderToStaticMarkup(
    <Sheet open={false} title="Details" placement="bottom" onClose={noop}>
      body
    </Sheet>,
  );
  expect(closed).not.toContain("body");
  const open = renderToStaticMarkup(
    <Sheet open title="Chat" placement="side" onClose={noop}>
      body
    </Sheet>,
  );
  expect(open).toContain('data-placement="side"');
  expect(open).toContain("Chat");
  expect(open).toContain("body");
});

describe("Transport", () => {
  const base: Omit<TransportProps, "intent"> = {
    title: "Multiplex TV",
    startAtSeconds: 0,
    drift: { kind: "Nudging", driftMs: 180 },
    seats,
    onSeek: noop,
    onPlayPause: noop,
    onReact: noop,
    onClose: noop,
  };
  const live: PlaybackIntent = {
    kind: "Hls",
    engine: "hls.js",
    media: "video",
    url: "http://pms/livetv/301/live.m3u8",
    live: true,
    startSeconds: 0,
  };

  test("live video shows the live badge, drift and seats, and no scrubber", () => {
    const html = renderToStaticMarkup(<Transport {...base} intent={live} />);
    expect(html).toContain("mpx-live-badge");
    expect(html).toContain("Catching up 180ms");
    expect(html).toContain("mpx-seat-dots");
    expect(html).toContain('aria-label="Reactions"');
    expect(html).not.toContain("mpx-scrubber");
  });

  test("VOD shows a scrubber; photos show no media controls", () => {
    expect(
      renderToStaticMarkup(<Transport {...base} intent={{ ...live, live: false }} />),
    ).toContain("mpx-scrubber");
    const photo = renderToStaticMarkup(
      <Transport {...base} intent={{ kind: "Image", url: "http://pms/photo.jpg" }} />,
    );
    expect(photo).toContain('data-media="photo"');
    expect(photo).not.toContain('aria-label="Play"');
  });

  test("VOD renders the cinema controls: seek slider, skips, play, volume, fullscreen, close", () => {
    const solo = renderToStaticMarkup(
      <Transport
        intent={{ ...live, live: false }}
        title="Wild Strawberries"
        meta={["1957", "91 min"]}
        startAtSeconds={0}
        drift={{ kind: "Solo" }}
        onSeek={noop}
        onPlayPause={noop}
        onClose={noop}
      />,
    );
    expect(solo).toMatch(/role="slider"[^>]*aria-label="Seek"/);
    expect(solo).toMatch(/role="slider"[^>]*aria-label="Volume"[^>]*aria-valuenow="100"/);
    expect(solo).toContain('aria-label="Skip back 10 seconds"');
    expect(solo).toContain('aria-label="Play"');
    expect(solo).toContain('aria-label="Skip forward 10 seconds"');
    expect(solo).toContain('aria-label="Mute"');
    expect(solo).toContain('aria-label="Fullscreen"');
    expect(solo).toContain('aria-label="Close"');
    expect(solo).toContain("Wild Strawberries");
    expect(solo).toContain("1957 · 91 min");
    expect(solo).toContain('data-layer="buffered"');
    expect(solo).toContain('data-layer="played"');
    // Solo playback: no room controls, no drift badge, no seat dots.
    expect(solo).not.toContain('aria-label="Reactions"');
    expect(solo).not.toContain('aria-label="Chat"');
    expect(solo).not.toContain("mpx-drift");
    expect(solo).not.toContain("mpx-seat-dots");
    // Stroke icons are decorative; the buttons carry the labels.
    expect(solo).toContain('stroke-linecap="round"');
  });

  test("live video cannot skip; photos keep only the title chrome and close", () => {
    const html = renderToStaticMarkup(<Transport {...base} intent={live} />);
    expect(html).toMatch(/aria-label="Skip back 10 seconds"[^>]*disabled=""/);
    expect(html).not.toContain('aria-label="Seek"');
    const photo = renderToStaticMarkup(
      <Transport {...base} intent={{ kind: "Image", url: "http://pms/photo.jpg" }} />,
    );
    expect(photo).toContain('aria-label="Close"');
    expect(photo).not.toContain('role="slider"');
    expect(photo).not.toContain("Skip back");
  });

  test("drift status follows arbiter actions", () => {
    expect(DriftStatus.fromAction({ kind: "none" })).toEqual({ kind: "InSync" });
    expect(DriftStatus.fromAction({ kind: "hard_seek", driftMs: -900, positionMs: 1 })).toEqual({
      kind: "Seeking",
      driftMs: -900,
    });
    expect(DriftStatus.label({ kind: "Seeking", driftMs: -900 })).toBe("Resyncing 0.9s");
  });
});

describe("Room", () => {
  const props: RoomProps = {
    title: "Movie Night",
    roomId: "room-1",
    phase: "lobby",
    seats,
    you: "alice",
    isHost: true,
    messages: [{ id: "m1", userId: 1, author: "bob", body: "Ready?", sentAtMs: 0 }],
    bursts: [],
    chatOpen: true,
    onReady: noop,
    onStart: noop,
    onSend: noop,
    onBurstDone: noop,
    onLeave: noop,
  };

  test("Start stays disabled until every seat is ready", () => {
    const waiting = renderToStaticMarkup(<Room {...props} />);
    expect(waiting).toMatch(/<button[^>]*disabled=""[^>]*>Start<\/button>/);
    expect(waiting).toContain("Ready?");
    const ready = renderToStaticMarkup(
      <Room {...props} seats={seats.map((s): SeatView => Object.assign({}, s, { ready: true }))} />,
    );
    expect(ready).not.toMatch(/disabled=""[^>]*>Start/);
    expect(renderToStaticMarkup(<Room {...props} isHost={false} />)).toContain(
      "Waiting for the host to start",
    );
  });

  test("reaction bursts are bounded by Multiplex tokens", () => {
    const bursts = Array.from({ length: 5 }, (_, i) => ({
      key: `r${i}`,
      reaction: { id: `r${i}`, userId: 1, author: "bob", emoji: "popcorn", sentAtMs: i },
    }));
    const html = renderToStaticMarkup(<ReactionBursts bursts={bursts} onDone={noop} />);
    expect(html.match(/class="mpx-burst"/g)).toHaveLength(MultiplexLimits.reactionMaxConcurrent);
    expect(html.match(/mpx-burst__particle/g)).toHaveLength(
      MultiplexLimits.reactionMaxConcurrent * MultiplexLimits.reactionParticles,
    );
    expect(html).toContain("🍿");
  });
});

describe("token discipline", () => {
  const root = new URL("../../../", import.meta.url).pathname;
  const sources = async (pattern: string) =>
    Promise.all(
      Array.from(new Glob(pattern).scanSync({ cwd: root }), async (path) => ({
        path,
        text: await Bun.file(root + path).text(),
      })),
    );

  test("CSS uses only defined Multiplex variables and no raw colours, lengths or timings", async () => {
    const generated = await Bun.file(
      new URL("../../../../../packages/tokens/generated/multiplex.css", import.meta.url),
    ).text();
    const defined = new Set(Array.from(generated.matchAll(/(--mpx-[\w-]+):/g), (m) => m[1]));
    const sheets = await sources("src/**/*.css");
    expect(sheets.map((s) => s.path).toSorted()).toEqual([
      "src/app/app.css",
      "src/components/ui/ui.css",
    ]);
    for (const { path, text } of sheets) {
      const css = text.replace(/\/\*[\s\S]*?\*\//g, "");
      const used = Array.from(css.matchAll(/var\((--mpx-[\w-]+)/g), (m) => m[1] ?? "");
      expect({ path, undefined: used.filter((name) => !defined.has(name)) }).toEqual({
        path,
        undefined: [],
      });
      expect({ path, hex: css.match(/#[0-9a-f]{3,8}\b/gi) }).toEqual({ path, hex: null });
      expect({ path, fn: css.match(/\b(rgba?|hsla?|oklch)\(/g) }).toEqual({ path, fn: null });
      expect({ path, px: css.match(/\b\d+(\.\d+)?(px|rem)\b/g) }).toEqual({ path, px: null });
      expect({ path, ms: css.match(/\b(\d+ms|[1-9]\d*(\.\d+)?s)\b/g) }).toEqual({ path, ms: null });
    }
  });

  test("components carry no raw hex colours", async () => {
    const components = await sources("src/**/*.tsx");
    expect(components.length).toBeGreaterThan(6);
    for (const { path, text } of components)
      if (!path.endsWith(".test.tsx"))
        expect({ path, hex: text.match(/#[0-9a-f]{6}\b/gi) }).toEqual({ path, hex: null });
  });

  test("motion respects prefers-reduced-motion", async () => {
    const css = await Bun.file(new URL("./ui.css", import.meta.url)).text();
    expect(css).toContain("@media (prefers-reduced-motion: reduce)");
  });
});
