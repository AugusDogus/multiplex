import { Effect, Result } from "effect";
import { type FormEvent, useCallback, useEffect, useRef, useState } from "react";
import { Auth, type Pin, type Session } from "../client/auth";
import { ClientIdentity, Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import { createWebClient, type WebClient } from "../client/index";
import type { Channel, Library, MediaItem } from "../client/library";
import type { SyncPlaySession } from "../client/syncplay/session";
import { type Room as RoomData, Together } from "../client/together";
import { MultiplexLimits, MultiplexLogo, PlayerIcon, Sheet } from "../components/ui";
import { DeepLink } from "./deepLink";
import { Details } from "./Details";
import { type Catalog, Home } from "./Home";
import { LibraryView } from "./LibraryView";
import { Invite, Profiles } from "./People";
import { describe, runCancellable, runResult } from "./run";
import { Search } from "./Search";
import { Storage } from "./storage";
import { type Planned, type PositionProbe, prepare, SoloPlayer, TogetherSession } from "./Watch";

type Ready = {
  readonly client: WebClient;
  readonly session: Session;
  /** Every verified server, owned first; `catalog.server` is the one being browsed. */
  readonly servers: readonly VerifiedServer[];
  readonly catalog: Catalog;
};

type View = { readonly kind: "Home" } | { readonly kind: "Library"; readonly library: Library };

type Screen =
  | { readonly kind: "Connect"; readonly error: string | null }
  | { readonly kind: "Linking"; readonly client: WebClient; readonly pin: Pin }
  | { readonly kind: "Loading"; readonly label: string }
  | { readonly kind: "Ready"; readonly ready: Ready };

type Joined = {
  readonly room: RoomData;
  readonly sync: SyncPlaySession;
  readonly item: MediaItem;
  readonly probe: PositionProbe;
  /** The server the room's item plays from; may differ from the one being browsed. */
  readonly server: VerifiedServer;
};

type Overlay =
  | { readonly kind: "None" }
  | { readonly kind: "Details"; readonly item: MediaItem }
  | { readonly kind: "Invite"; readonly item: MediaItem }
  | { readonly kind: "Rooms" }
  | { readonly kind: "Search" }
  | { readonly kind: "Settings" }
  | { readonly kind: "Playing"; readonly planned: Planned }
  | { readonly kind: "Together"; readonly joined: Joined };

const defaultEmulator = "http://127.0.0.1:32401";
const none: Overlay = { kind: "None" };
const home: View = { kind: "Home" };

function makeClient(endpoints: Endpoints) {
  return createWebClient({ endpoints, identity: ClientIdentity.make(Storage.clientIdentifier()) });
}

/** Libraries are required; Live TV and Continue Watching are optional on a server. */
function loadCatalog(client: WebClient, server: VerifiedServer) {
  return Effect.all(
    [
      client.libraries(server),
      Effect.result(client.channels(server)),
      Effect.result(client.continueWatching(server)),
    ],
    { concurrency: 3 },
  ).pipe(
    Effect.map(([libraries, channels, resume]) => {
      const catalog: Catalog = {
        server,
        libraries,
        channels: Result.getOrElse(channels, () => []),
        continueWatching: Result.getOrElse(resume, () => []),
      };
      // Say what is missing instead of failing the whole sign-in.
      const notices = [
        ...(Result.isFailure(channels)
          ? [`Live TV guide unavailable: ${describe(channels.failure)}`]
          : []),
        ...(Result.isFailure(resume)
          ? [`Continue Watching unavailable: ${describe(resume.failure)}`]
          : []),
      ];
      return { catalog, notice: notices.length > 0 ? notices.join(" ") : null };
    }),
  );
}

function load(client: WebClient, token: string) {
  return Effect.gen(function* () {
    const session = yield* client.signIn(token);
    const servers = yield* client.servers(session);
    const saved = Storage.server();
    const server = servers.find((s) => s.machineIdentifier === saved) ?? servers[0];
    const { catalog, notice } = yield* loadCatalog(client, server);
    const ready: Ready = { client, session, servers, catalog };
    return { ready, notice };
  });
}

function save(endpoints: Endpoints, token: string) {
  Storage.saveSession(
    endpoints.kind === "Live"
      ? { mode: "Live", token }
      : { mode: "Emulator", origin: endpoints.origin, token },
  );
}

export function App() {
  const [screen, setScreen] = useState<Screen>({ kind: "Connect", error: null });
  const [overlay, setOverlay] = useState<Overlay>(none);
  const [view, setView] = useState<View>(home);
  const [switching, setSwitching] = useState<string | null>(null);
  const [notice, setNotice] = useState<string | null>(null);
  const [linkAbort, setLinkAbort] = useState<AbortController | null>(null);
  /** A room link (`/?roomId=`, `/r/<id>`) waiting for sign-in to finish; kept across reloads. */
  const [pendingRoom, setPendingRoom] = useState<string | undefined>(
    () => DeepLink.parse(window.location.href)?.roomId ?? Storage.pendingRoom(),
  );
  const handledRoom = useRef<string | undefined>(undefined);

  // Capture an incoming room link once, then take it out of the address bar.
  useEffect(() => {
    if (!DeepLink.parse(window.location.href)) return;
    if (pendingRoom !== undefined) Storage.savePendingRoom(pendingRoom);
    window.history.replaceState(window.history.state, "", DeepLink.strip(window.location.href));
    // Runs on first mount only: later state changes never re-read the URL.
  }, []);

  const finish = useCallback(async (client: WebClient, token: string) => {
    setScreen({ kind: "Loading", label: "Signing in and finding your server…" });
    const result = await runResult(load(client, token));
    if (Result.isFailure(result)) {
      setScreen({ kind: "Connect", error: describe(result.failure) });
      return;
    }
    save(client.ctx.endpoints, token);
    setNotice(result.success.notice);
    setScreen({ kind: "Ready", ready: result.success.ready });
  }, []);

  useEffect(() => {
    const saved = Storage.session();
    if (!saved) return;
    const endpoints = saved.mode === "Live" ? Endpoints.live() : Endpoints.emulator(saved.origin);
    finish(makeClient(endpoints), saved.token);
  }, [finish]);

  // `/` opens search from anywhere on the home screens.
  const searchable = screen.kind === "Ready" && overlay.kind === "None";
  useEffect(() => {
    if (!searchable) return;
    const listener = (event: KeyboardEvent) => {
      if (event.key !== "/" || event.metaKey || event.ctrlKey || event.altKey) return;
      const target = event.target instanceof Element ? event.target : null;
      if (target?.closest("input, textarea, select, [contenteditable]")) return;
      event.preventDefault();
      setOverlay({ kind: "Search" });
    };
    window.addEventListener("keydown", listener);
    return () => window.removeEventListener("keydown", listener);
  }, [searchable]);

  async function link(endpoints: Endpoints) {
    const client = makeClient(endpoints);
    setScreen({ kind: "Loading", label: "Requesting a PIN from Plex…" });
    const pin = await runResult(client.createPin());
    if (Result.isFailure(pin)) {
      setScreen({ kind: "Connect", error: describe(pin.failure) });
      return;
    }
    const abort = new AbortController();
    setLinkAbort(abort);
    setScreen({ kind: "Linking", client, pin: pin.success });
    const token = await runCancellable(client.waitForToken(pin.success.id), abort.signal);
    setLinkAbort(null);
    if (token === undefined) return;
    if (Result.isFailure(token)) setScreen({ kind: "Connect", error: describe(token.failure) });
    else await finish(client, token.success);
  }

  function signOut() {
    if (overlay.kind === "Together") overlay.joined.sync.close();
    Storage.saveSession(null);
    Storage.saveServer(null);
    Storage.savePendingRoom(null);
    setPendingRoom(undefined);
    setOverlay(none);
    setView(home);
    setNotice(null);
    setScreen({ kind: "Connect", error: null });
  }

  /** Another Plex Home profile's token: sign in again as that profile, on its own servers. */
  function switchProfile(client: WebClient, token: string) {
    if (overlay.kind === "Together") overlay.joined.sync.close();
    Storage.saveServer(null);
    setOverlay(none);
    setView(home);
    setNotice(null);
    void finish(client, token);
  }

  async function enterRoom(
    ready: Ready,
    room: RoomData,
    item: MediaItem,
    server: VerifiedServer = ready.catalog.server,
  ) {
    const probe: PositionProbe = { current: () => undefined };
    const sync = await runResult(
      ready.client.syncplay(ready.session, room, {
        chatMax: MultiplexLimits.chatMaxMessages,
        localPositionMs: () => probe.current(),
      }),
    );
    if (Result.isFailure(sync)) setNotice(describe(sync.failure));
    else
      setOverlay({ kind: "Together", joined: { room, sync: sync.success, item, probe, server } });
  }

  async function joinRoom(ready: Ready, id: string) {
    const { client, session, servers } = ready;
    const room = await runResult(client.rooms.join(session, id));
    if (Result.isFailure(room)) return setNotice(describe(room.failure));
    const source = room.success.sourceUri
      ? Together.parseSourceUri(room.success.sourceUri)
      : undefined;
    const server = source
      ? servers.find((s) => s.machineIdentifier === source.machineIdentifier)
      : undefined;
    if (!source || !server)
      return setNotice(
        `Room ${id} plays from a server this browser is not connected to. Ask the host which server it is on.`,
      );
    const item = await runResult(client.item(server, source.key));
    if (Result.isFailure(item)) return setNotice(describe(item.failure));
    await enterRoom(ready, room.success, item.success, server);
  }

  // A room link opens the room as soon as this browser is signed in (now or after linking).
  useEffect(() => {
    if (screen.kind !== "Ready" || pendingRoom === undefined) return;
    setPendingRoom(undefined);
    Storage.savePendingRoom(null);
    // Effects may re-run (React dev double-invoke); a room link is acted on once.
    if (handledRoom.current === pendingRoom) return;
    handledRoom.current = pendingRoom;
    void joinRoom(screen.ready, pendingRoom);
  }, [screen, pendingRoom]);

  if (screen.kind === "Connect")
    return (
      <Connect
        error={screen.error}
        pendingRoom={pendingRoom}
        onLive={() => link(Endpoints.live())}
        onEmulator={(o) => link(Endpoints.emulator(o))}
      />
    );

  if (screen.kind === "Loading")
    return (
      <main className="web-center">
        <p className="web-muted" role="status">
          {screen.label}
        </p>
      </main>
    );

  if (screen.kind === "Linking") {
    const { client, pin } = screen;
    const endpoints = client.ctx.endpoints;
    return (
      <main className="web-center">
        <section className="web-card">
          <p className="web-overline">Link this browser</p>
          <p className="web-pin" aria-label={`PIN ${pin.code.split("").join(" ")}`}>
            {pin.code}
          </p>
          {endpoints.kind === "Live" ? (
            <p className="web-muted">
              Go to{" "}
              <a href={endpoints.linkUrl} target="_blank" rel="noreferrer">
                plex.tv/link
              </a>{" "}
              and enter this code. This page continues on its own.
            </p>
          ) : (
            <>
              <p className="web-muted">
                Local emulator: approve the PIN to stand in for plex.tv/link.
              </p>
              <button
                type="button"
                className="mpx-button"
                data-variant="primary"
                onClick={async () => {
                  const result = await runResult(
                    Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id),
                  );
                  if (Result.isFailure(result)) setNotice(describe(result.failure));
                }}
              >
                Approve PIN
              </button>
            </>
          )}
          {notice ? (
            <p className="web-notice" role="alert">
              {notice}
            </p>
          ) : null}
          <button
            type="button"
            className="mpx-button"
            data-variant="ghost"
            onClick={() => {
              linkAbort?.abort();
              setScreen({ kind: "Connect", error: null });
            }}
          >
            Cancel
          </button>
        </section>
      </main>
    );
  }

  const { ready } = screen;
  const { client, session, catalog, servers } = ready;

  async function play(item: MediaItem) {
    const result = await runResult(prepare(client, catalog.server, item));
    if (Result.isFailure(result)) setNotice(describe(result.failure));
    else setOverlay({ kind: "Playing", planned: result.success });
  }

  async function tune(channel: Channel) {
    const result = await runResult(
      client
        .liveStream(catalog.server, channel)
        .pipe(Effect.flatMap((item) => prepare(client, catalog.server, item))),
    );
    if (Result.isFailure(result)) setNotice(describe(result.failure));
    else setOverlay({ kind: "Playing", planned: result.success });
  }

  /** Re-read progress-bearing rows (Continue Watching, shelves) after playback or marking. */
  async function refresh() {
    const { server } = catalog;
    const result = await runResult(
      Effect.all([client.libraries(server), client.continueWatching(server)], { concurrency: 2 }),
    );
    if (Result.isFailure(result))
      return setNotice(
        `Could not refresh ${server.name}: ${describe(result.failure)} What you see may be out of date.`,
      );
    const [libraries, continueWatching] = result.success;
    setScreen((current) =>
      current.kind === "Ready" &&
      current.ready.catalog.server.machineIdentifier === server.machineIdentifier
        ? {
            kind: "Ready",
            ready: {
              ...current.ready,
              catalog: { ...current.ready.catalog, libraries, continueWatching },
            },
          }
        : current,
    );
  }

  async function switchServer(machineIdentifier: string) {
    const server = servers.find((s) => s.machineIdentifier === machineIdentifier);
    if (!server || server.machineIdentifier === catalog.server.machineIdentifier) return;
    setSwitching(server.name);
    const result = await runResult(loadCatalog(client, server));
    setSwitching(null);
    if (Result.isFailure(result))
      return setNotice(
        `Could not open ${server.name}: ${describe(result.failure)} You are still browsing ${catalog.server.name}.`,
      );
    Storage.saveServer(server.machineIdentifier);
    setNotice(result.success.notice);
    setView(home);
    setOverlay(none);
    setScreen({ kind: "Ready", ready: { ...ready, catalog: result.success.catalog } });
  }

  async function enter(room: RoomData, item: MediaItem, server: VerifiedServer = catalog.server) {
    await enterRoom(ready, room, item, server);
  }

  /** Watch Together starts by picking friends to invite; the room is created from there. */
  function watchTogether(item: MediaItem) {
    setOverlay({ kind: "Invite", item });
  }

  async function startRoom(item: MediaItem, users: readonly number[]) {
    const room = await runResult(
      client.rooms.create(session, {
        title: item.title,
        sourceUri: Together.sourceUri(catalog.server.machineIdentifier, item.key),
        ...(users.length > 0 ? { users } : {}),
      }),
    );
    if (Result.isFailure(room)) setNotice(describe(room.failure));
    else await enter(room.success, item);
  }

  const join = (id: string) => joinRoom(ready, id);

  async function leave(joined: Joined) {
    joined.sync.close();
    setOverlay(none);
    const isHost = joined.room.users[0]?.id === session.user.id;
    const result = await runResult(
      isHost
        ? client.rooms.remove(session, joined.room.id)
        : client.rooms.leave(session, joined.room.id),
    );
    if (Result.isFailure(result)) setNotice(describe(result.failure));
  }

  return (
    <div className="web-shell">
      <header className="web-header">
        <span className="web-brand">
          <MultiplexLogo />
          Multiplex
        </span>
        {servers.length > 1 ? (
          <ServerSwitcher servers={servers} current={catalog.server} onSwitch={switchServer} />
        ) : (
          <span className="web-muted">{catalog.server.name}</span>
        )}
        {switching ? (
          <span className="web-muted" role="status">
            Opening {switching}…
          </span>
        ) : null}
        <span className="web-spacer" />
        <button
          type="button"
          className="mpx-icon-button"
          aria-label="Search"
          aria-keyshortcuts="/"
          title="Search (/)"
          onClick={() => setOverlay({ kind: "Search" })}
        >
          <PlayerIcon name="search" small />
        </button>
        <button
          type="button"
          className="mpx-button"
          data-variant="secondary"
          onClick={() => setOverlay({ kind: "Rooms" })}
        >
          Rooms
        </button>
        <button
          type="button"
          className="mpx-button"
          data-variant="ghost"
          onClick={() => setOverlay({ kind: "Settings" })}
        >
          {session.user.title}
        </button>
      </header>
      {notice ? (
        <p className="web-notice web-notice--page" role="alert">
          {notice}{" "}
          <button
            type="button"
            className="mpx-button"
            data-variant="ghost"
            onClick={() => setNotice(null)}
          >
            Dismiss
          </button>
        </p>
      ) : null}
      {view.kind === "Library" ? (
        <LibraryView
          key={`${catalog.server.machineIdentifier}-${view.library.section.key}`}
          client={client}
          catalog={catalog}
          library={view.library}
          onSelect={(item) => setOverlay({ kind: "Details", item })}
          onBack={() => setView(home)}
        />
      ) : (
        <Home
          catalog={catalog}
          onSelect={(item) => setOverlay({ kind: "Details", item })}
          onPlay={play}
          onWatchTogether={watchTogether}
          onTune={tune}
          onSeeAll={(library) => {
            setView({ kind: "Library", library });
            window.scrollTo({ top: 0 });
          }}
        />
      )}
      <Sheet
        open={overlay.kind === "Search"}
        title="Search"
        placement="bottom"
        onClose={() => setOverlay(none)}
      >
        {overlay.kind === "Search" ? (
          <Search
            client={client}
            catalog={catalog}
            onSelect={(item) => setOverlay({ kind: "Details", item })}
          />
        ) : null}
      </Sheet>
      <Sheet
        open={overlay.kind === "Details"}
        title={overlay.kind === "Details" ? overlay.item.title : ""}
        placement="bottom"
        onClose={() => setOverlay(none)}
      >
        {overlay.kind === "Details" ? (
          <Details
            key={overlay.item.ratingKey}
            client={client}
            catalog={catalog}
            item={overlay.item}
            onSelect={(item) => setOverlay({ kind: "Details", item })}
            onPlay={play}
            onWatchTogether={watchTogether}
            onChanged={refresh}
          />
        ) : null}
      </Sheet>
      <Sheet
        open={overlay.kind === "Invite"}
        title={overlay.kind === "Invite" ? `Watch Together · ${overlay.item.title}` : ""}
        placement="bottom"
        onClose={() => setOverlay(none)}
      >
        {overlay.kind === "Invite" ? (
          <Invite
            key={overlay.item.ratingKey}
            client={client}
            session={session}
            item={overlay.item}
            onStart={(users) => startRoom(overlay.item, users)}
          />
        ) : null}
      </Sheet>
      <Sheet
        open={overlay.kind === "Rooms"}
        title="Watch Together rooms"
        placement="side"
        onClose={() => setOverlay(none)}
      >
        {overlay.kind === "Rooms" ? (
          <Rooms client={client} session={session} onJoin={join} />
        ) : null}
      </Sheet>
      <Sheet
        open={overlay.kind === "Settings"}
        title="Settings"
        placement="side"
        onClose={() => setOverlay(none)}
      >
        {overlay.kind === "Settings" ? (
          <Settings
            ready={ready}
            onSwitch={switchServer}
            onSwitchProfile={(token) => switchProfile(client, token)}
            onSignOut={signOut}
          />
        ) : null}
      </Sheet>
      {overlay.kind === "Playing" ? (
        <SoloPlayer
          key={overlay.planned.item.ratingKey}
          client={client}
          server={catalog.server}
          planned={overlay.planned}
          onClose={() => setOverlay(none)}
          onPlayNext={play}
          onProgressSaved={refresh}
        />
      ) : null}
      {overlay.kind === "Together" ? (
        <TogetherSession
          key={overlay.joined.room.id}
          client={client}
          server={overlay.joined.server}
          session={session}
          room={overlay.joined.room}
          sync={overlay.joined.sync}
          item={overlay.joined.item}
          probe={overlay.joined.probe}
          onLeave={() => leave(overlay.joined)}
          onProgressSaved={refresh}
        />
      ) : null}
    </div>
  );
}

function Connect(props: {
  readonly error: string | null;
  readonly pendingRoom: string | undefined;
  readonly onLive: () => void;
  readonly onEmulator: (origin: string) => void;
}) {
  const [origin, setOrigin] = useState(defaultEmulator);
  const [invalid, setInvalid] = useState<string | null>(null);
  function submit(event: FormEvent) {
    event.preventDefault();
    if (!URL.canParse(origin))
      return setInvalid(`"${origin}" is not a URL. Use the form ${defaultEmulator}.`);
    setInvalid(null);
    props.onEmulator(origin);
  }
  return (
    <main className="web-center">
      <section className="web-card">
        <MultiplexLogo className="web-hero-logo" label="Multiplex" />
        <h1 className="web-title">Watch together, straight from Plex.</h1>
        <p className="web-muted">
          This browser talks to plex.tv, your media server and Watch Together directly. No Multiplex
          account or backend is involved.
        </p>
        {props.error ? (
          <p className="web-notice" role="alert">
            {props.error}
          </p>
        ) : null}
        {props.pendingRoom ? (
          <p className="web-notice" role="status">
            Sign in to join Watch Together room <code>{props.pendingRoom}</code>. It opens as soon
            as you are in.
          </p>
        ) : null}
        <button type="button" className="mpx-button" data-variant="primary" onClick={props.onLive}>
          Sign in with Plex
        </button>
      </section>
      <form className="web-card" onSubmit={submit}>
        <p className="web-overline">Developer</p>
        <h2 className="web-subtitle">Connect to Local Emulator</h2>
        <p className="web-muted">
          Run <code>bun run emulate</code>, then connect. Same code paths, synthetic data.
        </p>
        <label className="web-field">
          <span>Emulator origin</span>
          <input
            className="mpx-input"
            value={origin}
            onChange={(e) => setOrigin(e.target.value)}
            inputMode="url"
          />
        </label>
        {invalid ? (
          <p className="web-notice" role="alert">
            {invalid}
          </p>
        ) : null}
        <button type="submit" className="mpx-button" data-variant="secondary">
          Connect to Local Emulator
        </button>
      </form>
    </main>
  );
}

function Rooms(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly onJoin: (id: string) => void;
}) {
  const { client, session } = props;
  const [rooms, setRooms] = useState<readonly RoomData[] | string | null>(null);
  const [id, setId] = useState("");
  useEffect(() => {
    let cancelled = false;
    runResult(client.rooms.list(session)).then((result) => {
      if (!cancelled)
        setRooms(Result.isSuccess(result) ? result.success : describe(result.failure));
    });
    return () => {
      cancelled = true;
    };
  }, [client, session]);
  return (
    <>
      <form
        className="web-row"
        onSubmit={(e) => {
          e.preventDefault();
          if (id.trim()) props.onJoin(id.trim());
        }}
      >
        <input
          className="mpx-input"
          value={id}
          onChange={(e) => setId(e.target.value)}
          placeholder="Room ID"
          aria-label="Room ID"
        />
        <button type="submit" className="mpx-button" data-variant="primary" disabled={!id.trim()}>
          Join
        </button>
      </form>
      {typeof rooms === "string" ? (
        <p className="web-notice" role="alert">
          {rooms}
        </p>
      ) : rooms === null ? (
        <p className="web-muted">Loading rooms…</p>
      ) : rooms.length === 0 ? (
        <p className="web-muted">
          No rooms you are invited to. Start one from any movie or episode.
        </p>
      ) : (
        <ul className="web-list">
          {rooms.map((room) => (
            <li key={room.id} className="web-row">
              <span>
                <strong>{room.title}</strong>
                <span className="web-muted"> · {room.users.length} invited</span>
              </span>
              <button
                type="button"
                className="mpx-button"
                data-variant="secondary"
                onClick={() => props.onJoin(room.id)}
              >
                Join
              </button>
            </li>
          ))}
        </ul>
      )}
    </>
  );
}

type Theme = "system" | "light" | "dark";

/** Header pill for picking which verified server to browse. */
function ServerSwitcher(props: {
  readonly servers: readonly VerifiedServer[];
  readonly current: VerifiedServer;
  readonly onSwitch: (machineIdentifier: string) => void;
}) {
  return (
    <label className="web-server-pill">
      <span className="mpx-visually-hidden">Server</span>
      <select
        value={props.current.machineIdentifier}
        onChange={(e) => props.onSwitch(e.target.value)}
      >
        {props.servers.map((server) => (
          <option key={server.machineIdentifier} value={server.machineIdentifier}>
            {server.name}
          </option>
        ))}
      </select>
    </label>
  );
}

const connectionLabel = (server: VerifiedServer) =>
  server.local ? "local" : server.relay ? "relay" : "remote";

function Settings(props: {
  readonly ready: Ready;
  readonly onSwitch: (machineIdentifier: string) => void;
  readonly onSwitchProfile: (token: string) => void;
  readonly onSignOut: () => void;
}) {
  const { session, catalog, client, servers } = props.ready;
  const [theme, setTheme] = useState<Theme>(() => {
    const current = document.documentElement.dataset.mpxTheme;
    return current === "light" || current === "dark" ? current : "system";
  });
  function choose(next: Theme) {
    setTheme(next);
    if (next === "system") delete document.documentElement.dataset.mpxTheme;
    else document.documentElement.dataset.mpxTheme = next;
  }
  return (
    <>
      <dl className="web-facts">
        <dt>Account</dt>
        <dd>{session.user.title}</dd>
        <dt>Server</dt>
        <dd>
          {catalog.server.name} ({connectionLabel(catalog.server)})
        </dd>
        <dt>Machine ID</dt>
        <dd>
          <code>{catalog.server.machineIdentifier}</code> · verified
        </dd>
        <dt>Mode</dt>
        <dd>
          {client.ctx.endpoints.kind === "Live"
            ? "Live Plex"
            : `Local emulator (${client.ctx.endpoints.origin})`}
        </dd>
      </dl>
      <Profiles client={client} session={session} onSwitched={props.onSwitchProfile} />
      {servers.length > 1 ? (
        <fieldset className="web-field">
          <legend>Servers</legend>
          <ul className="web-list">
            {servers.map((server) => {
              const current = server.machineIdentifier === catalog.server.machineIdentifier;
              return (
                <li key={server.machineIdentifier} className="web-row">
                  <span>
                    <strong>{server.name}</strong>
                    <span className="web-muted"> · {connectionLabel(server)}</span>
                  </span>
                  <button
                    type="button"
                    className="mpx-button"
                    data-variant={current ? "primary" : "secondary"}
                    aria-pressed={current}
                    disabled={current}
                    onClick={() => props.onSwitch(server.machineIdentifier)}
                  >
                    {current ? "Browsing" : "Switch"}
                  </button>
                </li>
              );
            })}
          </ul>
        </fieldset>
      ) : null}
      <fieldset className="web-field">
        <legend>Appearance</legend>
        <div className="web-row">
          {(["system", "light", "dark"] as const).map((option) => (
            <button
              key={option}
              type="button"
              className="mpx-button"
              data-variant={theme === option ? "primary" : "secondary"}
              aria-pressed={theme === option}
              onClick={() => choose(option)}
            >
              {option[0]?.toUpperCase()}
              {option.slice(1)}
            </button>
          ))}
        </div>
      </fieldset>
      <button
        type="button"
        className="mpx-button"
        data-variant="secondary"
        onClick={props.onSignOut}
      >
        Sign out
      </button>
    </>
  );
}
