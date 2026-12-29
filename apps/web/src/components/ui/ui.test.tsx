import { describe, expect, test } from "bun:test";
import { Glob } from "bun";
import { renderToStaticMarkup } from "react-dom/server";
import type { PlaybackIntent } from "../../client/playback";
import type { SettingsGroup } from "./PlayerSettings";
import { StreamStart } from "./playerStream";
import { Captions, ScrollLock } from "./Transport";
import {
  DriftStatus,
  People,
  PlayerSettings,
  Room,
  RoomPanel,
  type RoomPanelProps,
  type RoomProps,
  type SeatView,
  Transport,
  type TransportProps,
  UpNext,
} from "./index";

const noop = () => {};
const seats: readonly SeatView[] = [
  { name: "alice", host: true, you: true, ready: true },
  { name: "bob", host: false, you: false, ready: null },
];

const seated = (name: string, ready: boolean, you = false): SeatView => ({
  name,
  host: you,
  you,
  ready,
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
    expect(html).toContain(">Live<");
    expect(html).toContain("Catching up 180ms");
    expect(html).toContain("mpx-seat-dots");
    expect(html).not.toContain('aria-label="Seek"');
  });

  test("VOD shows a scrubber", () => {
    expect(
      renderToStaticMarkup(<Transport {...base} intent={{ ...live, live: false }} />),
    ).toContain('aria-label="Seek"');
  });

  test("while its stream is on the way, the bar shows where the title goes on and how long it is", () => {
    const html = renderToStaticMarkup(
      <Transport
        {...base}
        intent={{ ...live, live: false }}
        startAtSeconds={341}
        lengthSeconds={888}
      />,
    );
    expect(html).toContain('aria-valuetext="5:41 of 14:48"');
    expect(html).toContain('aria-disabled="true"');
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
    // It starts by itself, so it is not paused while its stream is on the way.
    expect(solo).toContain('aria-label="Pause"');
    expect(solo).toContain('aria-label="Skip forward 10 seconds"');
    expect(solo).toContain('aria-label="Mute"');
    expect(solo).toContain('aria-label="Fullscreen"');
    expect(solo).toContain('aria-label="Close"');
    expect(solo).toContain("Wild Strawberries");
    expect(solo).toContain("<span>1957</span><span>91 min</span>");
    expect(solo).toContain('data-layer="buffered"');
    expect(solo).toContain('data-layer="played"');
    // Solo playback: no room controls, no drift badge, no seat dots.
    expect(solo).not.toContain("mpx-seat-dots");
    // Stroke icons are decorative; the buttons carry the labels.
    expect(solo).toContain('stroke-linecap="round"');
  });

  test("live video cannot skip", () => {
    const html = renderToStaticMarkup(<Transport {...base} intent={live} />);
    expect(html).toMatch(/aria-label="Skip back 10 seconds"[^>]*disabled=""/);
    expect(html).not.toContain('aria-label="Seek"');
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

  test("the menu shows every setting's value, and only real choices open", () => {
    const groups: readonly SettingsGroup[] = [
      {
        id: "subtitles",
        label: "Subtitles",
        choices: [
          { id: "off", label: "None" },
          { id: "4", label: "English (SRT)" },
        ],
        selected: "4",
        onSelect: noop,
      },
      {
        id: "audio",
        label: "Audio Stream",
        choices: [{ id: "2", label: "Only track" }],
        selected: "2",
        onSelect: noop,
      },
    ];
    const menu = renderToStaticMarkup(
      <PlayerSettings
        groups={groups}
        toggles={[{ label: "Auto Play", on: true, onChange: noop }]}
      />,
    );
    expect(menu).toMatch(/<button[^>]*><span[^>]*>Subtitles<\/span><span[^>]*>English \(SRT\)</);
    expect(menu).toMatch(/<div[^>]*><span[^>]*>Audio Stream<\/span><span[^>]*>Only track</);
    expect(menu).toMatch(/role="switch"[^>]*aria-checked="true"[^>]*>Auto Play</);
    expect(menu).not.toContain('role="radio"');

    const pane = renderToStaticMarkup(<PlayerSettings groups={groups} initial="subtitles" />);
    expect(pane).toMatch(/role="radio"[^>]*aria-checked="false".*?None<\/button>/);
    expect(pane).toMatch(/role="radio"[^>]*aria-checked="true".*?English \(SRT\)<\/button>/);
    expect(pane).toContain('aria-label="Back from Subtitles"');
    expect(pane).not.toContain("Auto Play");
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

  test("a pause during the credits holds the countdown; one that ended goes on", () => {
    const credits = {
      title: "S02E01 · Orbit 3",
      onPlay: noop,
      autoplaySeconds: UpNext.autoplaySeconds,
      fromMs: 90_000,
    };
    expect(UpNext.countdownDue(credits, 95, false, true)).toBe(false);
    expect(UpNext.countdownDue(credits, 95, false, false)).toBe(true);
    // An ended element reports itself paused too.
    expect(UpNext.countdownDue(credits, 120, true, true)).toBe(true);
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
});

/** Each person's status line in rendered Room markup. */
const seatStates = (html: string) =>
  [...html.matchAll(/<(?:span|p) class="mpx-seat__state[^"]*">(.*?)<\/(?:span|p)>/g)].map(
    (m) => m[1],
  );

describe("Room", () => {
  const props: RoomProps = {
    title: "Movie Night",
    seats,
    people: People.of(
      seats.map((seat) => ({ name: seat.name, you: seat.you })),
      seats,
    ),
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

  test("the host reads who is missing, and that everyone is ready only once everyone is", () => {
    const me = seated("ada", true, true);
    const lobby = (names: readonly string[], here: readonly SeatView[] = [me]) => {
      const invited = [{ name: "Ada", you: true }, ...names.map((name) => ({ name, you: false }))];
      return renderToStaticMarkup(
        <Room {...props} seats={here} people={People.of(invited, here)} />,
      );
    };
    expect(lobby(["Jo"])).toContain("Jo has not joined yet. You can start without them.");
    expect(lobby(["Jo", "Sam"])).toContain("Jo and Sam have not joined yet.");
    expect(lobby(["Jo", "Sam", "Kim"])).toContain("3 friends have not joined yet.");
    expect(lobby([])).toContain("Nobody else is invited yet.");
    expect(lobby(["Jo"], [me, seated("jo", true)])).toContain(
      "Everyone you invited is ready. Start when you like.",
    );
    expect(lobby(["Jo", "Sam"], [me, seated("jo", true)])).not.toContain("Everyone");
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
    // Who is still buffering is the status line's business, not each person's.
    expect(renderToStaticMarkup(<Room {...props} />)).toContain("Waiting for bob to buffer");
  });

  test("one person on two devices is in the room once, ready when both are", () => {
    const invited = [
      { name: "Ada", you: true },
      { name: "Jo", you: false },
      { name: "Sam", you: false },
    ];
    const here = (phoneReady: boolean) =>
      People.here(
        People.of(invited, [
          seated("ada_", true),
          seated("ada", true, true),
          seated("jo", true),
          seated("jo_", phoneReady),
          seated("carol", true),
          seated("carol_", true),
        ]),
      );
    expect(here(true)).toEqual([
      seated("Ada", true, true),
      seated("Jo", true),
      seated("carol", true),
    ]);
    expect(here(false).find((seat) => seat.name === "Jo")?.ready).toBe(false);
  });

  test("the lobby lists everyone invited, and who is here", () => {
    const alice = { name: "alice", host: true, you: true, ready: true };
    const people = People.of(
      [
        { name: "Alice A.", you: true },
        { name: "Viewer 81", you: false },
        { name: "Viewer 82", you: false },
      ],
      [
        alice,
        { name: "viewer81", host: false, you: false, ready: true },
        { name: "carol", host: false, you: false, ready: null },
      ],
    );
    expect(people.map((person) => [person.name, person.status])).toEqual([
      ["Alice A.", "In lobby"],
      ["Viewer 81", "In lobby"],
      ["Viewer 82", "Invited"],
      ["carol", "In lobby"],
    ]);
    const html = renderToStaticMarkup(<Room {...props} people={people} />);
    expect(seatStates(html)).toEqual(["Ready", "Ready", "Invited", "In lobby"]);
    expect(html).toContain("4 invited");
  });

  test("someone here on two devices is listed once", () => {
    const seat = { name: "Viewer 81", host: false, you: false, ready: true };
    const people = People.of([{ name: "Viewer 81", you: false }], [seat, { ...seat }]);
    expect(people.map((person) => person.name)).toEqual(["Viewer 81"]);
    // SyncPlay names the second device "viewer81_".
    const named = ["viewer81_", "viewer81"].map((name) => ({ ...seat, name }));
    const here = People.of([{ name: "Viewer 81", you: false }], named);
    expect(here.map((person) => [person.name, person.status])).toEqual([["Viewer 81", "In lobby"]]);
  });
});

/** The text nodes of rendered markup, in order. */
const textNodes = (html: string) =>
  html
    .replace(/<[^>]*>/g, "|")
    .split("|")
    .filter((part) => part.trim() !== "");

describe("Room during playback", () => {
  const panel: RoomPanelProps = {
    seats,
    link: { url: "https://app.multiplex.gg/room/room-1", copy: async () => "Copied" },
    onLeave: noop,
  };
  test("the transport swaps its bare seat dots for a Room button, closed at first", () => {
    const transport: TransportProps = {
      title: "Orbit 1",
      intent: {
        kind: "Hls",
        engine: "hls.js",
        media: "video",
        url: "http://pms/video.m3u8",
        live: false,
        startSeconds: 0,
      },
      startAtSeconds: 0,
      autoplay: false,
      drift: { kind: "InSync" },
      seats,
      onSeek: noop,
      onPlayPause: noop,
      onClose: noop,
    };
    const html = renderToStaticMarkup(
      <Transport {...transport} roomPanel={<RoomPanel {...panel} />} />,
    );
    expect(html).toMatch(/<button[^>]*aria-expanded="false"[^>]*aria-label="Room"/);
    expect(html.match(/mpx-seat-dots/g)).toHaveLength(1);
    expect(html).not.toContain("Leave Room");
    expect(renderToStaticMarkup(<Transport {...transport} />)).not.toContain('aria-label="Room"');
  });

  test("the panel lists each participant's role and buffer state above the room actions", () => {
    const html = renderToStaticMarkup(<RoomPanel {...panel} invite={() => null} />);
    expect(textNodes(html)).toEqual([
      "Room",
      "2 viewers",
      "A",
      "alice (you)",
      "Host",
      "Ready",
      "B",
      "bob",
      "Guest",
      "Buffering",
      "Invite Friends",
      "Copy Room Link",
      "Copied",
      "Leave Room",
    ]);
  });

  test("a guest cannot invite, and an unseated host makes nobody else a guess", () => {
    const guest = textNodes(
      renderToStaticMarkup(
        <RoomPanel
          {...panel}
          seats={[
            { name: "bob", host: false, you: true, ready: true },
            { name: "cleo", host: false, you: false, ready: true },
          ]}
        />,
      ),
    );
    expect(guest).not.toContain("Invite Friends");
    expect(guest).toContain("Leave Room");
    expect(guest.filter((part) => part === "Guest")).toHaveLength(1);
  });
});

describe("styling discipline", () => {
  const root = new URL("../../../", import.meta.url).pathname;
  const sources = async (pattern: string) =>
    Promise.all(
      Array.from(new Glob(pattern).scanSync({ cwd: root }), async (path) => ({
        path,
        text: await Bun.file(root + path).text(),
      })),
    );

  test("components carry no raw hex colours", async () => {
    const components = await sources("src/**/*.tsx");
    expect(components.length).toBeGreaterThan(6);
    for (const { path, text } of components)
      if (!path.endsWith(".test.tsx") && !path.startsWith("src/components/settings/"))
        expect({ path, hex: text.match(/#[0-9a-f]{6}\b/gi) }).toEqual({ path, hex: null });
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
    people: People.of(
      seats.map((seat) => ({ name: seat.name, you: seat.you })),
      seats,
    ),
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
      /<span[^>]*aria-hidden="false">Copy Room Link<\/span><span[^>]*aria-hidden="true">Copied<\/span>/,
    );
    expect(html).not.toContain("mpx-toast");
    expect(renderToStaticMarkup(<Room {...lobby} />)).not.toContain("mpx-copy");
  });

  test("only the host can invite more friends, and the lobby never shows a room code", () => {
    const host = renderToStaticMarkup(<Room {...lobby} onInviteFriends={noop} />);
    expect(host).toContain('aria-label="Invite Friends"');
    expect(host).not.toContain("room-1");
    expect(
      renderToStaticMarkup(<Room {...lobby} isHost={false} onInviteFriends={noop} />),
    ).not.toContain("Invite Friends");
  });
});
