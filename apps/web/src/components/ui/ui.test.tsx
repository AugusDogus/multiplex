import { describe, expect, test } from "bun:test";
import { Glob } from "bun";
import { renderToStaticMarkup } from "react-dom/server";
import type { PlaybackIntent } from "../../client/playback";
import { FocusMemory, ShelfNav } from "./focus";
import { activeGroup, type SettingsGroup } from "./PlayerSettings";
import { Captions, ScrollLock, StreamStart } from "./Transport";
import {
  DriftStatus,
  Hero,
  MultiplexLogo,
  multiplexLogoPath,
  PlayerSettings,
  Room,
  type RoomProps,
  type SeatView,
  Sheet,
  Shelf,
  ShelfFocusProvider,
  Tile,
  Transport,
  type TransportProps,
  UpNext,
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
    // Progress is an inset rounded pill over a vignette, not a flush edge line.
    expect(poster).toMatch(
      /class="mpx-tile__progress"[^>]*><span class="mpx-tile__track"><span style="inline-size:25%"><\/span>/,
    );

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
      meta={["S1 · E2", "Orbit", "4m left"]}
      synopsis="A crew sets out."
      keyColor="rgb(1 2 3)"
      primary={{ label: "Play", onPress: noop }}
      secondary={{ label: "Watch Together", onPress: noop }}
      seats={seats}
    />,
  );
  expect(html).toContain("--hero-key:rgb(1 2 3)");
  expect(html.match(/class="mpx-button"/g)).toHaveLength(2);
  expect(html).toContain("2 watching together");
  // Title leads, then the meta line, then the synopsis, as on Android, iOS and Desktop.
  const order = ["mpx-hero__title", "mpx-hero__meta", "mpx-hero__synopsis", "mpx-hero__actions"];
  const positions = order.map((name) => html.indexOf(name));
  expect(positions).toEqual(positions.toSorted((a, b) => a - b));
  expect(html).toContain("S1 · E2 · Orbit · 4m left");
});

test("Sheet only renders its panel while open", () => {
  const closed = renderToStaticMarkup(
    <Sheet open={false} title="Details" placement="bottom" onClose={noop}>
      body
    </Sheet>,
  );
  expect(closed).not.toContain("body");
  const open = renderToStaticMarkup(
    <Sheet open title="Settings" placement="side" onClose={noop}>
      body
    </Sheet>,
  );
  expect(open).toContain('data-placement="side"');
  expect(open).toContain("Settings");
  expect(open).toContain("body");
});

describe("Transport", () => {
  const base: Omit<TransportProps, "intent"> = {
    title: "Multiplex TV",
    startAtSeconds: 0,
    autoplay: true,
    drift: { kind: "Nudging", driftMs: 180 },
    seats,
    onSeek: noop,
    onPlayPause: noop,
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
        autoplay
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

const group = (id: string, count: number): SettingsGroup => ({
  id,
  label: id[0]?.toUpperCase() + id.slice(1),
  choices: Array.from({ length: count }, (_, i) => ({ id: `${id}-${i}`, label: `${id} ${i}` })),
  selected: `${id}-0`,
  onSelect: noop,
});

describe("Player settings, skips and up next", () => {
  const vod: PlaybackIntent = {
    kind: "Hls",
    engine: "hls.js",
    media: "video",
    url: "http://pms/video.m3u8",
    live: false,
    startSeconds: 0,
  };
  const solo = {
    title: "Orbit 1",
    startAtSeconds: 0,
    autoplay: true,
    drift: { kind: "Solo" },
    onSeek: noop,
    onPlayPause: noop,
    onClose: noop,
  } satisfies Omit<TransportProps, "intent">;

  test("gear button sits beside volume and fullscreen for solo VOD", () => {
    const html = renderToStaticMarkup(<Transport {...solo} intent={vod} />);
    expect(html).toMatch(/aria-label="Mute".*aria-label="Settings".*aria-label="Fullscreen"/s);
    expect(html).toContain('aria-expanded="false"');
  });

  test("Watch Together offers no speed, so no gear without track pickers", () => {
    const together = renderToStaticMarkup(
      <Transport {...solo} drift={{ kind: "InSync" }} intent={vod} />,
    );
    expect(together).not.toContain('aria-label="Settings"');
    const withTracks = renderToStaticMarkup(
      <Transport
        {...solo}
        drift={{ kind: "InSync" }}
        intent={vod}
        settings={[
          {
            id: "audio",
            label: "Audio",
            choices: [
              { id: "1", label: "English" },
              { id: "2", label: "Commentary" },
            ],
            selected: "1",
            onSelect: noop,
          },
        ]}
      />,
    );
    expect(withTracks).toContain('aria-label="Settings"');
  });

  test("settings popover lists radio choices and omits groups with nothing to pick", () => {
    const html = renderToStaticMarkup(
      <PlayerSettings
        groups={[
          {
            id: "subtitles",
            label: "Subtitles",
            choices: [
              { id: "off", label: "Off" },
              { id: "4", label: "English (SRT)" },
            ],
            selected: "4",
            onSelect: noop,
          },
          {
            id: "audio",
            label: "Audio",
            choices: [{ id: "2", label: "Only track" }],
            selected: "2",
            onSelect: noop,
          },
        ]}
      />,
    );
    expect(html).toContain('role="radiogroup"');
    expect(html).toMatch(/role="radio"[^>]*aria-checked="false"[^>]*>Off</);
    expect(html).toMatch(/role="radio"[^>]*aria-checked="true"[^>]*>English \(SRT\)</);
    expect(html).not.toContain("Only track");
  });

  test("Skip Intro shows only while the playhead is inside the marker", () => {
    const at = (startMs: number) =>
      renderToStaticMarkup(
        <Transport
          {...solo}
          intent={vod}
          skips={[{ label: "Skip Intro", startMs, endMs: startMs + 60_000 }]}
        />,
      );
    expect(at(0)).toContain(">Skip Intro</button>");
    expect(at(10_000)).not.toContain("Skip Intro");
    expect(
      renderToStaticMarkup(
        <Transport
          {...solo}
          intent={{ ...vod, live: true }}
          skips={[{ label: "Skip Intro", startMs: 0, endMs: 60_000 }]}
        />,
      ),
    ).not.toContain("Skip Intro");
  });

  test("Up Next appears in the last 30 seconds or once credits start", () => {
    const prompt = { title: "S01E02 · Orbit 2", onPlay: noop };
    expect(UpNext.visible(prompt, 0, 0)).toBe(false);
    expect(UpNext.visible(prompt, 100, 140)).toBe(false);
    expect(UpNext.visible(prompt, 110, 140)).toBe(true);
    expect(UpNext.visible({ ...prompt, fromMs: 90_000 }, 95, 140)).toBe(true);
    expect(UpNext.visible(prompt, 0, Number.POSITIVE_INFINITY)).toBe(false);
  });

  test("autoplay counts down only once credits start or the media ends, never cutting content", () => {
    const prompt = { title: "S02E01 · Orbit 3", onPlay: noop };
    const auto = { ...prompt, autoplaySeconds: UpNext.autoplaySeconds };
    expect(UpNext.autoplaySeconds).toBe(10);
    expect(UpNext.countdownDue(prompt, 139, true)).toBe(false);
    expect(UpNext.countdownDue(auto, 115, false)).toBe(false);
    expect(UpNext.countdownDue(auto, 140, true)).toBe(true);
    expect(UpNext.countdownDue({ ...auto, fromMs: 90_000 }, 89, false)).toBe(false);
    expect(UpNext.countdownDue({ ...auto, fromMs: 90_000 }, 90, false)).toBe(true);
  });

  test("the full-bleed player hides the page scrollbar and restores it on close", () => {
    const style = { overflow: "auto" };
    const release = ScrollLock.hold(style);
    expect(style.overflow).toBe("hidden");
    release();
    expect(style.overflow).toBe("auto");
  });

  test("a re-plan of paused playback seeks the new stream and stays paused", async () => {
    let plays = 0;
    const element = (play: () => Promise<void>) => ({
      currentTime: 0,
      play: () => {
        plays++;
        return play();
      },
    });

    // Replanned while paused at 12:34: the replacement loads there and never plays on its own.
    const paused = element(() => Promise.resolve());
    expect(await StreamStart.begin(paused, { atSeconds: 754, autoplay: false })).toBe("Paused");
    expect(paused.currentTime).toBe(754);
    expect(plays).toBe(0);

    // Replanned while playing (or first opened): the replacement resumes playback.
    const playing = element(() => Promise.resolve());
    expect(await StreamStart.begin(playing, { atSeconds: 754, autoplay: true })).toBe("Playing");
    expect(playing.currentTime).toBe(754);
    expect(plays).toBe(1);

    // The browser's autoplay policy refusing play() surfaces as Blocked, not a thrown error.
    const refused = element(() => Promise.reject(new DOMException("denied", "NotAllowedError")));
    expect(await StreamStart.begin(refused, { autoplay: true })).toBe("Blocked");
    expect(refused.currentTime).toBe(0);
  });

  test("client-rendered subtitles attach to the video as a default native track", () => {
    const html = renderToStaticMarkup(
      <Transport
        {...solo}
        intent={vod}
        textTrack={{
          url: "blob:http://app/1",
          label: "Chinese (SRT) · Simplified",
          language: "zh",
        }}
      />,
    );
    expect(html).toMatch(
      /<video[^>]*><track kind="subtitles" src="blob:http:\/\/app\/1" label="Chinese \(SRT\) · Simplified" srcLang="zh" default=""\/><\/video>/,
    );
    expect(renderToStaticMarkup(<Transport {...solo} intent={vod} />)).not.toContain("<track");
  });

  test("settings use segmented tabs so Quality and Speed stay reachable; one list shows", () => {
    const groups = [
      group("audio", 3),
      group("subtitles", 40),
      group("quality", 4),
      group("speed", 6),
    ];
    const html = renderToStaticMarkup(<PlayerSettings groups={groups} />);
    expect(html.match(/role="tab"/g)).toHaveLength(4);
    expect(html).toMatch(/role="tab"[^>]*aria-selected="true"[^>]*>Audio</);
    expect(html).toMatch(/role="tab"[^>]*>Quality</);
    expect(html).toMatch(/role="tab"[^>]*>Speed</);
    expect(html).toContain('role="tabpanel"');
    expect(html).toContain("audio 2");
    expect(html).not.toContain("subtitles 39");
    expect(activeGroup(groups, "speed")?.id).toBe("speed");
    expect(activeGroup(groups, "gone")?.id).toBe("audio");
    expect(activeGroup([], undefined)).toBeUndefined();
  });
});

describe("Watched and See all", () => {
  test("completed tiles carry a checkmark badge", () => {
    const html = renderToStaticMarkup(
      <Tile shape={{ kind: "poster" }} title="First Light" watched onSelect={noop} />,
    );
    expect(html).toContain("mpx-tile__watched");
    expect(html).toContain('aria-label="First Light, watched"');
    expect(
      renderToStaticMarkup(<Tile shape={{ kind: "poster" }} title="New" onSelect={noop} />),
    ).not.toContain("mpx-tile__watched");
  });

  test("a shelf with See all links its title and ends with a See all cap", () => {
    const html = renderToStaticMarkup(
      <Shelf
        id="movies"
        title="Movies"
        items={["a", "b"]}
        itemKey={(i) => i}
        renderTile={(i, nav) => (
          <Tile shape={{ kind: "poster" }} title={i} onSelect={noop} {...nav} />
        )}
        onSeeAll={noop}
      />,
    );
    expect(html).toContain('class="mpx-shelf__link"');
    expect(html).toMatch(/class="mpx-shelf__more" data-index="2" tabindex="-1"[^>]*>See all</);
  });
});

/** Each seat's status line in rendered Room markup. */
const seatStates = (html: string) =>
  [...html.matchAll(/<(?:span|p) class="mpx-seat__state[^"]*">(.*?)<\/(?:span|p)>/g)].map(
    (m) => m[1],
  );

describe("Room", () => {
  const props: RoomProps = {
    title: "Movie Night",
    seats,
    isHost: true,
    onStart: noop,
    onLeave: noop,
  };

  test("Start stays disabled until every seat is ready", () => {
    const waiting = renderToStaticMarkup(<Room {...props} />);
    expect(waiting).toMatch(/<button[^>]*disabled=""[^>]*>.*Start<\/button>/);
    const ready = renderToStaticMarkup(
      <Room {...props} seats={seats.map((s): SeatView => Object.assign({}, s, { ready: true }))} />,
    );
    expect(ready).not.toMatch(/disabled=""[^>]*>.*Start/);
    expect(renderToStaticMarkup(<Room {...props} isHost={false} />)).toContain(
      "Waiting for the host to start",
    );
  });

  test("readiness is a read-only buffer status per seat, never a ready-up button", () => {
    const buffering = seats.map((s): SeatView => Object.assign({}, s, { ready: false }));
    for (const html of [
      renderToStaticMarkup(<Room {...props} />),
      renderToStaticMarkup(<Room {...props} seats={buffering} isHost={false} />),
    ]) {
      expect(html).not.toMatch(/i(&#x27;|')m ready/i);
      expect(html).not.toMatch(/mark ready/i);
      expect(html).not.toContain("Not ready");
      expect(html).not.toContain("aria-pressed");
      const buttons = [...html.matchAll(/<button[^>]*>(.*?)<\/button>/g)].map((m) => m[1] ?? "");
      expect(buttons.some((label) => /ready|buffering/i.test(label))).toBe(false);
    }
    expect(seatStates(renderToStaticMarkup(<Room {...props} />))).toEqual([
      "Host · Ready",
      "Buffering",
    ]);
    expect(seatStates(renderToStaticMarkup(<Room {...props} seats={buffering} />))).toEqual([
      "Host · Buffering",
      "Buffering",
    ]);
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
    const sheets = (await sources("src/**/*.css")).filter(
      (s) => s.path !== "src/styles/globals.css",
    );
    expect(sheets.map((s) => s.path).toSorted()).toEqual(["src/components/ui/ui.css"]);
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
      if (!path.endsWith(".test.tsx") && !path.startsWith("src/components/settings/"))
        expect({ path, hex: text.match(/#[0-9a-f]{6}\b/gi) }).toEqual({ path, hex: null });
  });

  test("motion respects prefers-reduced-motion", async () => {
    const css = await Bun.file(new URL("./ui.css", import.meta.url)).text();
    expect(css).toContain("@media (prefers-reduced-motion: reduce)");
  });
});

describe("settings popover polish", () => {
  const subtitles: SettingsGroup = {
    id: "subtitles",
    label: "Subtitles",
    choices: [
      { id: "off", label: "Off" },
      { id: "4", label: "English (SRT)" },
      { id: "5", label: "Spanish (SRT)" },
    ],
    selected: "4",
    onSelect: noop,
  };

  test("choices carry an SVG checkmark slot, shown only on the selected row", () => {
    const html = renderToStaticMarkup(<PlayerSettings groups={[subtitles]} />);
    expect(html).not.toMatch(/[○•]/);
    expect(html.match(/class="mpx-settings__check"/g)).toHaveLength(3);
    expect(html).toMatch(
      /aria-checked="true"[^>]*>English \(SRT\)<span class="mpx-settings__check" aria-hidden="true"><svg class="mpx-player-icon"/,
    );
  });

  test("the popover grows from its trigger corner, never from nothing", async () => {
    const css = await Bun.file(new URL("./ui.css", import.meta.url)).text();
    const popover = css.slice(css.indexOf(".mpx-settings {"), css.indexOf(".mpx-settings__group"));
    expect(popover).toContain("transform-origin: bottom right");
    expect(popover).toContain("transform: scale(var(--web-press-scale))");
    expect(popover).toContain("var(--mpx-duration-lift) var(--mpx-ease)");
    expect(popover).not.toContain("scale(0)");
  });

  test("C turns subtitles off, then back on to the same track", () => {
    expect(Captions.toggle(subtitles, undefined)).toBe("off");
    const off = { ...subtitles, selected: "off" };
    expect(Captions.toggle(off, "5")).toBe("5");
    expect(Captions.toggle(off, undefined)).toBe("4");
    expect(Captions.toggle(off, "gone")).toBe("4");
    expect(
      Captions.toggle({ ...off, choices: [{ id: "off", label: "Off" }] }, "4"),
    ).toBeUndefined();
    expect(Captions.toggle(undefined, "4")).toBeUndefined();
  });
});

describe("Watch Together invite", () => {
  const lobby: RoomProps = {
    title: "Movie Night",
    seats,
    isHost: true,
    onStart: noop,
    onLeave: noop,
  };

  test("the lobby offers a one-click copy whose labels share one cell", () => {
    const html = renderToStaticMarkup(
      <Room
        {...lobby}
        link={{ url: "https://app.multiplex.gg/room/room-1", copy: async () => "Copied" }}
      />,
    );
    expect(html).toContain("mpx-button mpx-copy");
    expect(html).toContain('data-state="Idle"');
    expect(html).toMatch(
      /<span[^>]*aria-hidden="false">Copy room link<\/span><span[^>]*aria-hidden="true">Copied<\/span>/,
    );
    expect(html).not.toContain("mpx-toast");
    expect(renderToStaticMarkup(<Room {...lobby} />)).not.toContain("mpx-copy");
  });

  test("only the host can invite more friends, and the lobby never shows a room code", () => {
    const host = renderToStaticMarkup(<Room {...lobby} onInviteFriends={noop} />);
    expect(host).toContain(">Invite friends</button>");
    expect(host).not.toContain("room-1");
    expect(
      renderToStaticMarkup(<Room {...lobby} isHost={false} onInviteFriends={noop} />),
    ).not.toContain("Invite friends");
  });
});
