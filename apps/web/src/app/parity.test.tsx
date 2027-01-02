import { afterAll, afterEach, beforeAll, describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect, Schema as S } from "effect";
import type { ReactElement } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import type { Session } from "../client/auth";
import { ClientIdentity, Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import type { Friend } from "../client/home";
import { createWebClient } from "../client/index";
import { type Channel, Library, type MediaItem } from "../client/library";
import { Quality } from "../client/playback";
import { SyncPlayWire } from "../client/syncplay/frames";
import { BufferReadiness, type BufferSnapshot, ReadyPublisher } from "../client/syncplay/readiness";
import { connectSyncPlay, type SyncPlaySession } from "../client/syncplay/session";
import type { Room } from "../client/together";
import { RoomPanel } from "../components/ui";
import { MobileNav } from "../components/v1/MobileNav";
import { SettingsView } from "../components/v1/SettingsView";
import { Connect } from "./App";
import { RoomsView } from "./Rooms";
import { CommandPalette, ShortcutsDialog } from "./CommandPalette";
import { Details } from "./Details";
import { type Catalog, Home } from "./Home";
import { LibraryView } from "./LibraryView";
import { InviteFriendsForm, InviteForm } from "./People";
import type { PaletteAction } from "./palette";
import { Route } from "./router";
import { runResult } from "./run";
import { PhotoViewer } from "./PhotoViewer";
import { type Planned, SoloPlayer, TogetherSession } from "./Watch";
import { begunOf } from "./testHome";
import { alwaysThere } from "./serverWatch";

/** `spec/conformance/parity.contract.json`, decoded at the boundary: only what this suite reads. */
const Contract = S.Struct({
  formatting: S.Struct({
    episodeCode: S.Array(S.Struct({ season: S.Int, episode: S.Int, expected: S.String })),
    duration: S.Array(S.Struct({ durationMs: S.Finite, expected: S.String })),
    remainingTime: S.Array(
      S.Struct({ durationMs: S.Finite, viewOffsetMs: S.Finite, expected: S.String }),
    ),
    itemCount: S.Array(S.Struct({ count: S.Int, expected: S.String })),
  }),
  actionLabels: S.Struct({
    signIn: S.String,
    library: S.String,
    resume: S.String,
    watchTogether: S.String,
    markWatched: S.String,
    markUnwatched: S.String,
    addToPlaylist: S.String,
    inviteFriends: S.String,
    copyRoomLink: S.String,
    leaveRoom: S.String,
  }),
  navigation: S.Struct({ mobileTabs: S.Array(S.String) }),
  syncplayWire: S.Struct({
    liveAllowedTopLevelKeys: S.Array(S.String),
    liveBannedTopLevelKeys: S.Array(S.String),
    liveBannedStateFields: S.Array(S.String),
    liveRequiredPostHelloFrames: S.Array(S.String),
  }),
  bannedLiveUiStrings: S.Array(S.String),
  syncplayReady: S.Struct({ bannedManualReadyUiStrings: S.Array(S.String) }),
  screens: S.Struct({ web: S.Array(S.String) }),
});
const contract = S.decodeUnknownSync(Contract)(
  await Bun.file(
    new URL("../../../../spec/conformance/parity.contract.json", import.meta.url),
  ).json(),
);

const labels = contract.actionLabels;

const noop = () => {};
const resolved = () => Promise.resolve();

describe("formatting vectors", () => {
  test("episode codes", () => {
    for (const v of contract.formatting.episodeCode) {
      expect(Format.episodeCode(v.season, v.episode)).toBe(v.expected);
      const episode: MediaItem = {
        ratingKey: "e",
        key: "/library/metadata/e",
        type: "episode",
        title: "Pilot",
        parentIndex: v.season,
        index: v.episode,
      };
      expect(Library.episodeCode(episode)).toBe(v.expected);
    }
  });

  test("durations", () => {
    for (const v of contract.formatting.duration)
      expect(Format.duration(v.durationMs)).toBe(v.expected);
  });

  test("time left, as item pages show it", () => {
    for (const v of contract.formatting.remainingTime) {
      expect(Format.remainingTime(v.durationMs, v.viewOffsetMs)).toBe(v.expected);
    }
  });

  test("item counts", () => {
    for (const v of contract.formatting.itemCount)
      expect(Format.itemCount(v.count)).toBe(v.expected);
  });
});

/** A stand-in browser WebSocket that records what the client sends. */
class FakeSocket extends EventTarget {
  static readonly CONNECTING = 0;
  static readonly OPEN = 1;
  static readonly CLOSING = 2;
  static readonly CLOSED = 3;
  static opened: FakeSocket[] = [];
  readonly sent: string[] = [];
  readyState = FakeSocket.CONNECTING;
  constructor(readonly url: string) {
    super();
    FakeSocket.opened.push(this);
    queueMicrotask(() => {
      this.readyState = FakeSocket.OPEN;
      this.dispatchEvent(new Event("open"));
    });
  }
  send(data: string) {
    this.sent.push(data);
  }
  close(code = 1000, reason = "") {
    if (this.readyState === FakeSocket.CLOSED) return;
    this.readyState = FakeSocket.CLOSED;
    this.dispatchEvent(new CloseEvent("close", { code, reason }));
  }
  /** A frame from the server. */
  receive(frame: unknown) {
    this.dispatchEvent(new MessageEvent("message", { data: JSON.stringify(frame) }));
  }
}

const realWebSocket = globalThis.WebSocket;
const useFakeSockets = () => {
  FakeSocket.opened = [];
  Object.defineProperty(globalThis, "WebSocket", { value: FakeSocket, configurable: true });
};
afterEach(() => {
  Object.defineProperty(globalThis, "WebSocket", { value: realWebSocket, configurable: true });
});

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const Frame = S.fromJsonString(S.Record(S.String, S.Json));
const decodeFrame = S.decodeUnknownSync(Frame);
const parseFrame = (raw: string) => decodeFrame(raw);

/** The newest fake socket, once the client has opened it. */
async function socket() {
  await settle();
  const last = FakeSocket.opened.at(-1);
  if (last === undefined) throw new Error("the client never opened a SyncPlay socket");
  return last;
}

const liveState = (counters: object, paused = true, position = 0) => ({
  State: {
    playstate: { paused, position, setBy: null },
    ignoringOnTheFly: counters,
    ping: { latencyCalculation: 1, serverRtt: 0 },
  },
});

/** Every outbound frame obeys the live wire: allowed keys only, no Multiplex extensions. */
function expectLiveWire(sent: readonly string[]) {
  const { liveAllowedTopLevelKeys, liveBannedTopLevelKeys, liveBannedStateFields } =
    contract.syncplayWire;
  expect(sent.length).toBeGreaterThan(0);
  for (const raw of sent) {
    const keys = Object.keys(parseFrame(raw));
    expect(keys).toHaveLength(1);
    for (const key of keys) {
      expect(liveAllowedTopLevelKeys).toContain(key);
      expect(liveBannedTopLevelKeys).not.toContain(key);
    }
    for (const field of liveBannedStateFields) expect(raw).not.toContain(`"${field}"`);
  }
}

const roomSource = "server://abc/com.plexapp.plugins.library/library/metadata/101";
const liveRoom: Room = {
  id: "8f2c1a",
  title: "Movie Night",
  type: "movie",
  sourceUri: roomSource,
  syncplayHost: "syncplay.plex.tv",
  syncplayPort: 443,
  users: [
    { id: 1, title: "Augie" },
    { id: 2, title: "Sam" },
  ],
};

/** The `Set.ready` frame a player sends for `value`. */
const isReady = (value: boolean) => ({ Set: { ready: { isReady: value } } });
const readyFrames = (ws: FakeSocket) =>
  ws.sent.filter((raw) => raw.includes('"ready"')).map(parseFrame);
/** A <video> buffer reading for a 2h 1m movie. */
const media = (readyState: number, bufferedEnd: number, currentTime = 0): BufferSnapshot => ({
  readyState,
  currentTime,
  duration: 7260,
  bufferedEnd,
});

describe("live SyncPlay wire (syncplay.plex.tv)", () => {
  test("hosts classify as live or emulator", () => {
    expect(SyncPlayWire.fromUrl("wss://syncplay.plex.tv/ws")).toBe("Live");
    expect(SyncPlayWire.fromUrl("wss://eu-1.syncplay.plex.services/ws")).toBe("Live");
    expect(SyncPlayWire.fromUrl("ws://127.0.0.1:32401/ws")).toBe("Emulator");
    expect(SyncPlayWire.fromUrl("wss://evilplex.tv/ws")).toBe("Emulator");
  });

  test("Hello, List + Set.file, State play/pause/seek and Set.ready use only live frames", async () => {
    useFakeSockets();
    const client = createWebClient({
      endpoints: Endpoints.live(),
      identity: ClientIdentity.make("parity"),
    });
    const connecting = Effect.runPromise(client.syncplay(session, liveRoom));
    const ws = await socket();
    expect(new URL(ws.url).hostname).toBe("syncplay.plex.tv");
    expect(new URL(ws.url).searchParams.has("X-Plex-Token")).toBe(false);
    expect(ws.sent.map((f) => Object.keys(parseFrame(f)))).toEqual([["Hello"]]);

    ws.receive({ Hello: { version: "1.6.4", username: "augie", room: { name: liveRoom.id } } });
    const afterHello = ws.sent.slice(1).map(parseFrame);
    const required = contract.syncplayWire.liveRequiredPostHelloFrames.map((name) => {
      const [key, field] = name.split(".");
      return afterHello.find((frame) => {
        if (key === undefined || !(key in frame)) return false;
        const body = frame[key];
        return field === undefined || (typeof body === "object" && body !== null && field in body);
      });
    });
    expect(required.every((frame) => frame !== undefined)).toBe(true);
    expect(afterHello).toContainEqual({
      Set: { file: { name: JSON.stringify({ ads: { playing: false }, uri: roomSource }) } },
    });

    ws.receive(liveState({}));
    const sync = await connecting;
    // A Ping is not live SyncPlay: it is never answered with a Pong.
    ws.receive({ Ping: 1 });
    await Effect.runPromise(sync.setPaused(false, 0));
    await Effect.runPromise(sync.seek(30_000));
    await Effect.runPromise(sync.setPaused(true, 30_000));
    await Effect.runPromise(sync.setReady(true));
    ws.receive(liveState({ server: 4 }, false, 30));
    const keys = ws.sent.map((f) => Object.keys(parseFrame(f))[0]);
    expect(keys.filter((k) => k === "State").length).toBeGreaterThanOrEqual(5);
    expect(ws.sent.map(parseFrame)).toContainEqual({ Set: { ready: { isReady: true } } });
    expectLiveWire(ws.sent);
    sync.close();
  });

  test("the idle liveness probe on live Plex is a List, and it keeps a quiet link open", async () => {
    useFakeSockets();
    const connecting = Effect.runPromise(
      connectSyncPlay({
        url: "wss://syncplay.plex.tv/ws",
        room: liveRoom.id,
        username: "augie",
        liveness: { idlePingMs: 5, pongTimeoutMs: 200 },
      }),
    );
    const ws = await socket();
    ws.receive({ Hello: { version: "1.6.4", username: "augie", room: { name: liveRoom.id } } });
    ws.receive(liveState({}));
    const sync = await connecting;
    const before = ws.sent.length;
    await new Promise((resolve) => setTimeout(resolve, 30));
    const probes = ws.sent.slice(before).map(parseFrame);
    expect(probes).toContainEqual({ List: {} });
    ws.receive({ List: { [liveRoom.id]: { augie: { isReady: null } } } });
    expect(sync.isOpen()).toBe(true);
    expectLiveWire(ws.sent);
    sync.close();
  });

  test("the player's buffer, never a button, drives Set.ready: once per change, again after a reconnect", async () => {
    useFakeSockets();
    const hello = { Hello: { version: "1.6.4", username: "augie", room: { name: liveRoom.id } } };
    const connecting = Effect.runPromise(
      connectSyncPlay({
        url: "wss://syncplay.plex.tv/ws",
        room: liveRoom.id,
        username: "augie",
        liveness: "off",
      }),
    );
    const first = await socket();
    first.receive(hello);
    first.receive(liveState({}));
    const sync = await connecting;
    const errors: string[] = [];
    const ready = ReadyPublisher.make({
      isOpen: () => sync.isOpen(),
      send: (value) => runResult(sync.setReady(value)),
      onError: (error) => errors.push(error.message),
    });
    const flowing = { waiting: false, stalled: false, seeking: false };

    // As the <video> loads, buffers and rebuffers: loadstart, loadedmetadata, canplay, progress,
    // canplaythrough, waiting.
    ready.report(BufferReadiness.of(media(0, 0), BufferReadiness.loading));
    ready.report(BufferReadiness.of(media(1, 0), BufferReadiness.loading));
    ready.report(BufferReadiness.of(media(3, 4), flowing));
    ready.report(BufferReadiness.of(media(3, 12), flowing));
    ready.report(BufferReadiness.of(media(4, 30), flowing));
    ready.report(BufferReadiness.of(media(2, 30, 30), { ...flowing, waiting: true }));
    await settle();
    expect(readyFrames(first)).toEqual([isReady(false), isReady(true), isReady(false)]);

    ready.report(BufferReadiness.of(media(4, 60, 30), flowing));
    await settle();
    expect(readyFrames(first)).toEqual([
      isReady(false),
      isReady(true),
      isReady(false),
      isReady(true),
    ]);

    // A fresh link has heard nothing: the current readiness goes out once more, and only once.
    const reconnecting = Effect.runPromise(sync.reconnect());
    const second = await socket();
    second.receive(hello);
    second.receive(liveState({}));
    await reconnecting;
    ready.relink();
    ready.report(BufferReadiness.of(media(4, 61, 31), flowing));
    await settle();
    expect(readyFrames(second)).toEqual([isReady(true)]);

    // Over a closed link nothing is sent, and nothing fails.
    sync.close();
    ready.report(BufferReadiness.of(media(2, 61, 61), { ...flowing, stalled: true }));
    await settle();
    expect(readyFrames(second)).toEqual([isReady(true)]);
    expect(errors).toEqual([]);
    expectLiveWire(first.sent);
    expectLiveWire(second.sent);
  });
});

// ---- Screens ---------------------------------------------------------------------------------

const secrets = { server: "server-token-parity", account: "account-token-parity" };
const server: VerifiedServer = {
  name: "Augie's Haus",
  machineIdentifier: "abc",
  uri: "https://10-0-0-2.abc.plex.direct:32400",
  accessToken: secrets.server,
  local: true,
  relay: false,
};
const session: Session = {
  user: {
    id: 1,
    uuid: "u1",
    username: "augie",
    title: "Augie",
    thumb: "https://plex.tv/users/u1/avatar",
  },
  token: secrets.account,
};
const client = createWebClient({
  endpoints: Endpoints.live(),
  identity: ClientIdentity.make("parity"),
});

function movie(ratingKey: string, extra: Partial<MediaItem> = {}): MediaItem {
  return {
    ratingKey,
    key: `/library/metadata/${ratingKey}`,
    type: "movie",
    title: `Feature ${ratingKey}`,
    summary: "A film.",
    year: 2005,
    thumb: `/library/metadata/${ratingKey}/thumb/1`,
    art: `/library/metadata/${ratingKey}/art/1`,
    duration: 7_260_000,
    Media: [
      {
        container: "mp4",
        videoCodec: "h264",
        audioCodec: "aac",
        Part: [{ id: 9, key: `/library/parts/${ratingKey}/1/file.mp4`, container: "mp4" }],
      },
    ],
    ...extra,
  };
}
const show: MediaItem = {
  ratingKey: "s1",
  key: "/library/metadata/s1/children",
  type: "show",
  title: "The Show",
  summary: "A show.",
  thumb: "/library/metadata/s1/thumb/1",
  leafCount: 10,
  viewedLeafCount: 2,
};
const episode = movie("e1", {
  type: "episode",
  title: "Pilot",
  grandparentTitle: "The Show",
  parentIndex: 1,
  index: 1,
  viewOffset: 600_000,
});
const channel: Channel = {
  id: "ch1",
  title: "Multiplex TV",
  epgIdentifier: "tv.plex.providers.epg.xmltv:73",
  vcn: "2",
  thumb: "/library/metadata/ch1/thumb",
};
const photo = movie("p1", { type: "photo", title: "Beach" });

function catalog(extra: Partial<Catalog> = {}): Catalog {
  return {
    server,
    libraries: [
      {
        kind: "movies",
        section: { key: "1", type: "movie", title: "Movies" },
        items: [movie("m1")],
      },
      { kind: "tv", section: { key: "2", type: "show", title: "TV Shows" }, items: [show] },
      { kind: "photos", section: { key: "3", type: "photo", title: "Photos" }, items: [photo] },
      { kind: "tv", section: { key: "4", type: "show", title: "Empty" }, items: [] },
    ],
    channels: [channel],
    continueWatching: [episode],
    hubs: [],
    pinned: [],
    ...extra,
  };
}

const settingsAccount = {
  session,
  server,
  servers: [server, { ...server, machineIdentifier: "cabin", name: "Cabin" }],
  homeUsers: [],
  onSwitchProfile: () => Promise.resolve(undefined),
  onSwitchServer: noop,
};

const friends: readonly Friend[] = [
  { id: 2, title: "Sam", thumb: "https://plex.tv/users/2/avatar" },
  { id: 3, title: "Alex" },
];

const actions: readonly PaletteAction[] = [
  { id: "home", label: "Go to Home", icon: "home", run: noop },
  { id: "watchlist", label: "Open Watchlist", icon: "watchlist", run: noop },
  { id: "appearance", label: "Appearance settings", icon: "settings", run: noop },
];

const env = {
  decodingInfo: () => Promise.resolve({ supported: true, smooth: true }),
  canPlayNativeHls: false,
  mseSupported: true,
  hdrScreen: true,
};

async function planned(item: MediaItem): Promise<Planned> {
  const prefs = { quality: Quality.original, tracks: { kind: "ServerDefault" } } as const;
  const intent = await Effect.runPromise(
    client.plan(server, item, env, {
      offsetSeconds: 0,
      viewport: { width: 1920, height: 1080 },
      quality: prefs.quality,
      tracks: prefs.tracks,
    }),
  );
  return { item, intent, prefs };
}

/** A room member's SyncPlay session in the lobby: two seats, nothing playing yet. */
const lobby: SyncPlaySession = fromPartial({
  username: () => "augie",
  room: liveRoom.id,
  seats: () =>
    new Map([
      ["augie", { username: "augie", isReady: true }],
      ["sam", { username: "sam", isReady: null }],
    ]),
  state: () => ({
    commandId: 0,
    paused: true,
    positionMs: 0,
    atMs: 0,
    authority: { kind: "Confirmed" },
  }),
  hasAuthoritativeState: () => false,
  isOpen: () => true,
  subscribe: () => noop,
});

type Screen = {
  readonly name: string;
  readonly element: ReactElement;
  /** Text every render must contain: the screen's real controls. */
  readonly controls: readonly string[];
};

const screens: readonly Screen[] = [
  {
    // The same screen for someone who came to the plain address: the front door.
    name: "connect",
    element: <Connect error={null} wanted={{ kind: "Home" }} onLive={noop} onEmulator={noop} />,
    controls: ["Multiplex", labels.signIn, "not affiliated with or endorsed by Plex"],
  },
  {
    name: "connect",
    element: (
      <Connect
        error={null}
        wanted={{ kind: "Room", roomId: liveRoom.id }}
        onLive={noop}
        onEmulator={noop}
      />
    ),
    controls: ["Multiplex", labels.signIn, "Sign in to open the Watch Together room"],
  },
  {
    name: "home",
    element: (
      <Home
        catalog={catalog()}
        watchlist={{ kind: "Unknown" }}
        onSelectWatchlist={noop}
        onSelect={noop}
        onPlay={noop}
        begun={begunOf(catalog())}
        onWatchTogether={noop}
        onOpenHub={noop}
        onOpenWatchlist={noop}
      />
    ),
    controls: ["Continue Watching", "S1 · E1", "The Show", "Recently Added in Movies"],
  },
  {
    name: "library",
    element: (
      <LibraryView
        client={client}
        catalog={catalog()}
        route={{ kind: "Section", sectionKey: "2", pivot: "library" }}
        onRoute={noop}
        onOpenHub={noop}
        onSelect={noop}
        onOpenCollection={noop}
        onTune={noop}
        onOpenPlaylist={noop}
      />
    ),
    controls: ["Sort by Title", "Loading TV Shows"],
  },
  {
    name: "rooms",
    element: (
      <RoomsView
        client={client}
        servers={[server]}
        rooms={{ kind: "Loaded", rooms: [liveRoom] }}
        isRefreshing={false}
        onRefresh={noop}
        onOpen={noop}
        onRemove={() => Promise.resolve(true)}
      />
    ),
    controls: ["Movie Night", "Augie, Sam", "Join with a link", "Refresh rooms"],
  },
  {
    name: "details-movie",
    element: (
      <Details
        client={client}
        catalog={catalog()}
        item={movie("m1")}
        onSelect={noop}
        onOpenKey={noop}
        onPlay={noop}
        onWatchTogether={noop}
        onOpenPerson={noop}
        onMarked={noop}
        watchlist={{ kind: "Unknown" }}
        onSetWatchlist={() => Promise.resolve(true)}
        onRemoveFromContinueWatching={() => Promise.resolve(true)}
      />
    ),
    controls: ["Play", labels.markWatched, "Share", "More options for", "2005", "2h 1m"],
  },
  {
    name: "details-movie",
    element: (
      <Details
        client={client}
        catalog={catalog()}
        item={movie("m2", { viewOffset: 600_000 })}
        onSelect={noop}
        onOpenKey={noop}
        onPlay={noop}
        onWatchTogether={noop}
        onOpenPerson={noop}
        onMarked={noop}
        watchlist={{ kind: "Unknown" }}
        onSetWatchlist={() => Promise.resolve(true)}
        onRemoveFromContinueWatching={() => Promise.resolve(true)}
      />
    ),
    controls: [labels.resume, labels.markWatched],
  },
  {
    name: "details-show",
    element: (
      <Details
        client={client}
        catalog={catalog()}
        item={show}
        onSelect={noop}
        onOpenKey={noop}
        onPlay={noop}
        onWatchTogether={noop}
        onOpenPerson={noop}
        onMarked={noop}
        watchlist={{ kind: "Unknown" }}
        onSetWatchlist={() => Promise.resolve(true)}
        onRemoveFromContinueWatching={() => Promise.resolve(true)}
      />
    ),
    controls: [labels.markWatched, "Loading seasons"],
  },
  {
    name: "watch-solo",
    element: (
      <SoloPlayer
        reach={alwaysThere}
        client={client}
        server={server}
        playing={{
          kind: "Playing",
          item: movie("m1"),
          stream: { kind: "Open", planned: await planned(movie("m1")) },
        }}
        session={session}
        onStartRoom={() => Promise.resolve(undefined)}
        onClose={noop}
        onPlayNext={noop}
        onProgressSaved={noop}
      />
    ),
    controls: ["Feature m1", "2005", "2h 1m", "<video", 'aria-label="Watch Together"'],
  },
  {
    // The contract counts a photo as something watched alone.
    name: "watch-solo",
    element: (
      <PhotoViewer
        client={client}
        server={server}
        photo={photo}
        list={[photo, { ...photo, ratingKey: "p2", title: "Pier" }]}
        onTurn={noop}
        onClose={noop}
      />
    ),
    controls: ["Beach", "1 of 2", 'aria-label="Next photo"', 'aria-label="Close"'],
  },
  {
    name: "watch-room",
    element: (
      <TogetherSession
        reach={alwaysThere}
        client={client}
        server={server}
        session={session}
        room={liveRoom}
        sync={lobby}
        item={movie("101")}
        probe={{ current: () => undefined }}
        onOpenNext={() => Promise.resolve(undefined)}
        onLeave={noop}
        onProgressSaved={noop}
      />
    ),
    controls: [
      "Watch Together",
      "Participants",
      "In lobby",
      "Everyone is here. Start when you like.",
      "Start",
      labels.inviteFriends,
      labels.copyRoomLink,
      labels.leaveRoom,
    ],
  },
  {
    name: "watch-room",
    element: (
      <RoomPanel
        seats={[
          { name: "augie", host: true, you: true, ready: true },
          { name: "sam", host: false, you: false, ready: null },
        ]}
        link={{ url: "https://app.multiplex.gg/room/8f2c1a", copy: async () => "Copied" }}
        onLeave={noop}
        invite={() => null}
      />
    ),
    controls: [labels.inviteFriends, labels.copyRoomLink, labels.leaveRoom],
  },
  {
    name: "command-palette",
    element: (
      <CommandPalette
        client={client}
        servers={[server]}
        actions={actions}
        text=""
        onText={noop}
        recent={{ list: ["sintel"], add: noop, remove: noop, clear: noop }}
        onSelect={noop}
        onClose={noop}
      />
    ),
    controls: ["Recent", "sintel", "Go to Home", "Open Watchlist", "Appearance settings"],
  },
  {
    name: "settings",
    element: <SettingsView page="appearance" onOpenPage={noop} account={settingsAccount} />,
    controls: ["Appearance", "Color scheme", "System", "Light", "Dark", "Themes", "Add theme"],
  },
  {
    name: "settings-playback",
    element: <SettingsView page="playback" onOpenPage={noop} account={settingsAccount} />,
    // Agreed for every app, in this order.
    controls: [
      "Quality at Home",
      "Quality Away",
      "Audio Language",
      "Subtitle Language",
      "Show Subtitles",
      "Auto Play",
    ],
  },
  {
    name: "settings",
    element: <SettingsView page="account" onOpenPage={noop} account={settingsAccount} />,
    controls: ["Server", "Cabin", "Plex Pass", "Plex Account", "Plex Billing", "About Multiplex"],
  },
  {
    name: "people-invite",
    element: (
      <InviteForm
        item={movie("m1")}
        friends={{ kind: "Loaded", value: friends }}
        onStart={resolved}
        onCancel={noop}
      />
    ),
    controls: ["Sam", "Alex", "Create room"],
  },
  {
    name: "people-invite",
    element: (
      <InviteForm
        item={movie("m1")}
        friends={{ kind: "Loaded", value: [] }}
        onStart={resolved}
        onCancel={noop}
      />
    ),
    controls: ["Add Plex friends at plex.tv to invite them to Watch Together.", "Create room"],
  },
  {
    name: "people-invite",
    element: (
      <InviteForm
        item={movie("m1")}
        friends={{ kind: "Failed", problem: { text: "Plex did not answer." } }}
        onStart={resolved}
        onCancel={noop}
      />
    ),
    controls: ["Could not load your Plex friends. Plex did not answer.", "Create room"],
  },
  {
    name: "people-invite",
    element: (
      <InviteFriendsForm
        client={client}
        session={session}
        roomId={liveRoom.id}
        members={new Set([1, 2])}
        friends={{ kind: "Loaded", value: friends }}
        onInvited={noop}
        onDone={noop}
      />
    ),
    controls: ["Alex", "Invite", "Done"],
  },
  {
    name: "people-invite",
    element: (
      <InviteFriendsForm
        client={client}
        session={session}
        roomId={liveRoom.id}
        members={new Set([1])}
        friends={{ kind: "Loaded", value: [] }}
        onInvited={noop}
        onDone={noop}
      />
    ),
    controls: ["Add Plex friends at plex.tv to invite them to Watch Together.", "Done"],
  },
  {
    name: "shortcuts",
    element: <ShortcutsDialog onClose={noop} />,
    controls: ["Keyboard shortcuts"],
  },
];

/** Visible text of rendered markup: tags dropped, the entities React emits decoded. */
const textOf = (html: string) =>
  html
    .replace(/<[^>]*>/g, " ")
    .replace(/&#x27;/g, "'")
    .replace(/&quot;/g, '"')
    .replace(/&amp;/g, "&")
    .replace(/&lt;/g, "<")
    .replace(/&gt;/g, ">");

test("the phone nav has exactly the contract's tabs", () => {
  const html = renderToStaticMarkup(
    <MobileNav
      account={{
        session,
        server,
        servers: [server],
        homeUsers: [],
        onSwitchProfile: () => Promise.resolve(undefined),
        onSwitchServer: noop,
        onSettings: noop,
        onSignOut: noop,
      }}
      picker={{
        current: Route.home,
        pinning: null,
        groups: [],
        pins: [],
        onOpenServerSection: noop,
        onTogglePin: noop,
        onOpenLiveTv: noop,
        onRetryServer: noop,
      }}
      overlay={null}
      onOverlay={noop}
      lastLibrary={undefined}
      onOpenLibrary={noop}
      onNavigate={noop}
      onSearch={noop}
    />,
  );
  // Each tab is an icon followed by its label; the avatar's initials are not a tab.
  const tabs = [...html.matchAll(/<span>([^<]+)<\/span><\/(?:a|button)>/g)].map((m) => m[1]);
  expect(tabs.toSorted()).toEqual([...contract.navigation.mobileTabs].toSorted());
});

describe("every web screen", () => {
  // The room lobby builds its link from `window.location` and asks the history whether its player was
  // closed; nothing else of the DOM is needed.
  const hadWindow = Object.getOwnPropertyDescriptor(globalThis, "window");
  beforeAll(() => {
    Object.defineProperty(globalThis, "window", {
      value: { history: { state: null }, location: new URL("https://app.multiplex.gg/") },
      configurable: true,
    });
  });
  afterAll(() => {
    if (hadWindow) Object.defineProperty(globalThis, "window", hadWindow);
    else Reflect.deleteProperty(globalThis, "window");
  });

  test("the sweep covers every screen the contract lists", () => {
    expect([...new Set(screens.map((s) => s.name))].toSorted()).toEqual(
      [...contract.screens.web].toSorted(),
    );
  });

  for (const screen of screens)
    test(`${screen.name} renders its controls, no banned copy and no token in a link`, () => {
      const html = renderToStaticMarkup(screen.element);
      for (const control of screen.controls) expect(html).toContain(control);
      const text = textOf(html);
      for (const banned of [
        ...contract.bannedLiveUiStrings,
        ...contract.syncplayReady.bannedManualReadyUiStrings,
      ]) {
        expect(text.toLowerCase()).not.toContain(banned.toLowerCase());
        expect(html.toLowerCase()).not.toContain(banned.toLowerCase());
      }
      const attributes = [...html.matchAll(/\s(?:href|src)="([^"]*)"/g)].map((m) => m[1] ?? "");
      for (const value of attributes) {
        expect(value).not.toContain("X-Plex-Token");
        expect(value).not.toContain(secrets.server);
        expect(value).not.toContain(secrets.account);
      }
      expect(html).not.toContain("X-Plex-Token");
    });
});
