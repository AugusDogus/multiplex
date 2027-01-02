/** The account: signing in, reaching its server, and the catalog that came back. */
import { Result } from "effect";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import type { Pin } from "../client/auth";
import { Endpoints } from "../client/config";
import type { ListedServer, VerifiedServer } from "../client/discovery";
import { HomePinRejected, PinExpired } from "../client/errors";
import type { HomeUser } from "../client/home";
import type { WebClient } from "../client/index";
import { Problem } from "../client/problem";
import { currentRoute, write } from "./addressBar";
import { CatalogCache, Ready } from "./catalogCache";
import { EmulatorSwitch } from "./emulatorSwitch";
import {
  boot,
  endpointsOf,
  isWanted,
  makeClient,
  rejectedSignIn,
  save,
  savedSession,
  type Screen,
} from "./firstScreen";
import type { Catalog } from "./Home";
import { linkUnreachable } from "./linkProblems";
import {
  loadServer,
  openAccount,
  type Opened,
  type Read,
  reopenServer,
  serverAnswers,
  type Unreached,
} from "./openAccount";
import { type Owner, owns } from "./owner";
import type { Page } from "./page";
import { PageDisk, pagesOwner } from "./pageDisk";
import { PendingAuth } from "./pendingAuth";
import { PictureStore } from "./pictureStore";
import { PlexSignIn } from "./plexPin";
import type { ReachActions } from "./Reach";
import { Reaching, reconnect, type Reconnect } from "./reconnect";
import { Route } from "./router";
import { runCancellable, runResult } from "./run";
import { makeServerWatch } from "./serverWatch";
import { SessionFingerprint, Storage } from "./storage";
import { UnsentPlaces } from "./unsentPlaces";
import type { Notices } from "./useNotice";

/**
 * What the viewer changed since the app opened, so that a catalog read before a change never
 * undoes it.
 */
export type Edits = {
  /** How many times the pins changed. */
  pins: number;
  /** How many times the watchlist changed. */
  watchlist: number;
  /** Titles removed from Continue Watching, each as `titleOn` its server. */
  readonly removed: Set<string>;
};

/** Plex has approved the PIN before it sends the viewer back, so the wait is only for its answer. */
const comeBackMs = 2_000;

/** Nothing of the account stays in this browser, nor what a player that closes now has to say. */
function forget() {
  PageDisk.wipe();
  void PictureStore.clear();
  UnsentPlaces.of(undefined);
  Storage.forget();
}

export function useAccount(page: Page, notices: Notices) {
  const [screen, setScreen] = useState<Screen>(boot);
  /** What the server or Plex left out of the pages, apart from anything the viewer did. */
  const [missing, setMissing] = useState<Problem | null>(null);
  const [signingIn, setSigningIn] = useState(false);
  /** The wait for a PIN to be approved. */
  const approval = useRef<AbortController | null>(null);
  /** The tries to open the account, until one does or the sign-in is refused. */
  const reach = useRef<Reconnect | null>(null);
  /** Every server of the account, once the slowest has answered or timed out. */
  const everyServer = useRef<Promise<readonly VerifiedServer[]>>(Promise.resolve([]));
  /** Settles that promise, for whoever asks before the account has opened. */
  const named = useRef<(servers: Promise<readonly VerifiedServer[]>) => void>(() => {});
  const latest = useRef<Ready | undefined>(undefined);
  latest.current = screen.kind === "Ready" ? screen.ready : undefined;
  /** The server that the latest try opens, if one is asked for. */
  const wanted = useRef<string>(undefined);
  const [edits] = useState<Edits>(() => ({ pins: 0, watchlist: 0, removed: new Set() }));

  // Before a page asks where the viewer was in a title.
  const viewer = latest.current?.session.user.uuid;
  useLayoutEffect(() => UnsentPlaces.of(viewer), [viewer]);

  /** A server that was opened, as it is known now. */
  const openedServer = (machineIdentifier: string) => {
    const ready = latest.current;
    const server =
      ready &&
      (Ready.catalogOf(ready, machineIdentifier)?.server ??
        // A room or a song can be on one that no page was opened of.
        ready.servers.find((known) => known.machineIdentifier === machineIdentifier));
    return ready && server && { ready, server };
  };
  const [watch] = useState(() =>
    makeServerWatch<{ readonly token: string; readonly read: Read }>({
      isWatched: (id) => {
        const home = latest.current?.catalog.server.machineIdentifier;
        return id === home || (home !== undefined && id === page.latestServer());
      },
      answers: async (id) => {
        const opened = openedServer(id);
        return opened === undefined || serverAnswers(opened.ready.client, opened.server);
      },
      reopen: async (id, tries, signal) => {
        const opened = openedServer(id);
        if (opened === undefined) return { kind: "Failed", failure: { why: "Server" } };
        const { client, session } = opened.ready;
        const { token } = session;
        const outcome = await reopenServer(client, token, opened.server, { tries, signal });
        return outcome.kind === "Opened"
          ? { kind: "Opened", value: { token, read: outcome.value } }
          : outcome;
      },
      onOpened: (id, { token, read }) => {
        if (id === latest.current?.catalog.server.machineIdentifier) setMissing(read.notice);
        change(token, (ready) => Ready.reopen(ready, read.catalog, edits.removed));
      },
      onRejected: () => reject(),
    }),
  );

  /** Browse now on one server; the account's others join the list when they have answered. */
  function addServers(token: string, servers: Promise<readonly VerifiedServer[]>) {
    named.current(servers);
    everyServer.current = servers;
    void servers.then((all) =>
      setScreen((now) =>
        now.kind === "Ready" && now.ready.session.token === token && now.ready.servers !== all
          ? { ...now, ready: { ...now.ready, servers: all } }
          : now,
      ),
    );
  }

  /** Nothing of this account stays open, or still lands in the next one. */
  function leave() {
    const stage = page.latestStage();
    if (stage.kind === "Together") stage.joined.sync.close();
    page.abandon();
    page.setOverlay(null);
    page.toHome();
  }

  function reject() {
    leave();
    watch.stop();
    forget();
    setScreen({ kind: "Connect", error: rejectedSignIn });
  }

  /** Changes what is known of the account on screen, unless another one has taken its place. */
  const change = (token: string, update: (ready: Ready) => Ready) =>
    setScreen((now) =>
      now.kind === "Ready" && now.ready.session.token === token
        ? { ...now, ready: update(now.ready) }
        : now,
    );

  const [kept] = useState(() => {
    const keep = (part: Pick<Catalog, "rooms"> | Pick<Catalog, "begunElsewhere">) => {
      const token = latest.current?.session.token;
      if (token !== undefined)
        change(token, (ready) => Ready.changeAll(ready, (catalog) => ({ ...catalog, ...part })));
    };
    return {
      keepRooms: (rooms: Catalog["rooms"]) => {
        if (JSON.stringify(latest.current?.catalog.rooms) !== JSON.stringify(rooms))
          keep({ rooms });
      },
      keepBegunElsewhere: (begunElsewhere: Catalog["begunElsewhere"]) => keep({ begunElsewhere }),
    };
  });

  /** Everything Plex said, in place of whatever was on screen. */
  function show(token: string, { ready, notice, everyServer: servers }: Opened) {
    const shown = latest.current?.catalog.server.machineIdentifier;
    const opened = ready.catalog.server.machineIdentifier;
    const linked = Route.server(currentRoute());
    // The numbers in a link to another server mean nothing on this one.
    if (linked !== undefined && linked !== opened) page.toHome(page.latestStage());
    // Another server than the one on screen: its pages and items mean nothing here.
    if (shown !== undefined && shown !== opened) {
      page.toHome();
      write(Route.home, "replace");
    }
    setMissing(notice);
    setScreen({ kind: "Ready", ready, freshness: "Live" });
    addServers(token, servers);
    const last = Storage.server();
    // A link leads away from Home's server for a visit. Anything else opens the next Home.
    if (last !== undefined && linked === opened && last !== opened)
      void bringHome(ready, last, servers);
    else if (Storage.session()?.token === token) Storage.saveServer(opened);
    // Plex was too slow to say what is on the watchlist, so it is asked again by itself.
    if (ready.catalog.watchlist === undefined) void readWatchlist(ready);
  }

  /**
   * Reads Home's server after the app has opened on another one, for a link. A viewer who went on
   * to Home before that keeps the one they see, as when this server does not answer.
   */
  async function bringHome(
    { client, session }: Ready,
    machineIdentifier: string,
    servers: Promise<readonly VerifiedServer[]>,
  ) {
    const server = (await servers).find((s) => s.machineIdentifier === machineIdentifier);
    if (server === undefined) return;
    const read = await runResult(loadServer(client, server));
    if (Result.isFailure(read)) return;
    const { catalog } = read.success;
    const isAway = page.latestServer() !== undefined && Storage.server() === machineIdentifier;
    change(session.token, (now) =>
      isAway ? Ready.moveHome(now, catalog) : Ready.visit(now, catalog),
    );
  }

  async function readWatchlist({ client, session }: Ready) {
    const changes = edits.watchlist;
    const entries = await runResult(client.watchlist(session));
    if (Result.isSuccess(entries) && edits.watchlist === changes)
      change(session.token, (now) =>
        Ready.changeAll(now, (catalog) => ({ ...catalog, watchlist: entries.success })),
      );
  }

  /**
   * Opens the account, trying again until it does. `Cached` keeps what was here last time on
   * screen meanwhile and swaps the live catalog in silently; `Fresh` has nothing to show yet.
   */
  function connect(client: WebClient, token: string, from: "Fresh" | "Cached") {
    reach.current?.stop();
    watch.stop();
    everyServer.current = new Promise((resolve) => {
      named.current = resolve;
    });
    let over: "Fresh" | "Cached" | "Opened" = from;
    /** What shows already is from today, so that nobody is told it is from last time. */
    let isToday = false;
    /** The server whose pages show already. */
    let cached = from === "Cached" ? latest.current?.catalog.server.machineIdentifier : undefined;
    const tries = () => reach.current ?? undefined;
    if (cached !== undefined) watch.starting(cached, tries);
    /** Shows `ready` while the rest is read. */
    function showFirst(ready: Ready) {
      over = "Cached";
      cached = ready.catalog.server.machineIdentifier;
      watch.starting(cached, tries);
      setScreen({ kind: "Ready", ready, freshness: "Cached" });
    }
    /** What Home shows, of the server that it is on. A link to another one waits for that. */
    function showHome(ready: Ready) {
      const id = ready.catalog.server.machineIdentifier;
      const linked = Route.server(currentRoute());
      const last = Storage.server();
      if (over !== "Fresh" || (linked ?? id) !== id || (last ?? id) !== id) return;
      isToday = true;
      showFirst(ready);
    }
    /** The last Home of a server with a token of its own, once plex.tv has given that. */
    function showLast(servers: readonly ListedServer[]) {
      if (over !== "Fresh") return;
      const last = CatalogCache.last(client.ctx.endpoints, token);
      const id = last?.server.machineIdentifier;
      const listed = servers.find((server) => server.machineIdentifier === id);
      if (last === undefined || listed === undefined || !isWanted(last)) return;
      showFirst(CatalogCache.restore(client, token, last, listed.accessToken));
    }
    if (over === "Fresh") {
      // Kept before anything answers: the sign-in is good, whatever the server does.
      save(client.ctx.endpoints, token);
      const last = CatalogCache.last(client.ctx.endpoints, token);
      if (last?.access === "Account" && isWanted(last))
        showFirst(CatalogCache.restore(client, token, last, token));
      else setScreen({ kind: "Reaching", client, token, state: Reaching.first });
    }
    let since = { pins: edits.pins, watchlist: edits.watchlist };
    reach.current = reconnect<Opened, Unreached>({
      attempt: (failed, signal) => {
        since = { pins: edits.pins, watchlist: edits.watchlist };
        const last = Storage.server();
        // What is on screen already is on the last server, so only a fresh start follows a link.
        const linked = over === "Fresh" ? Route.server(currentRoute()) : undefined;
        const preferred = linked ?? last;
        wanted.current = preferred;
        return openAccount(client, token, {
          preferred,
          otherwise: last,
          tries: failed,
          signal,
          onListed: (servers) => {
            if (!signal.aborted) showLast(servers);
          },
          onHome: (ready) => {
            if (!signal.aborted) showHome(ready);
          },
        });
      },
      onChange: (state) => {
        if (over === "Opened") {
          // It is open, and only read again for a viewer who is back. The watch knows how to ask
          // whether the server is gone: this may be plex.tv, which no page needs.
          if (state.failure === undefined) return;
          reach.current?.stop();
          const home = latest.current?.catalog.server.machineIdentifier;
          if (home !== undefined) watch.doubt(home);
        } else if (over === "Cached" && cached !== undefined) {
          if (!isToday || state.failure !== undefined) watch.show(cached, state);
        } else {
          // What was open over the skeleton does not come back after the card that takes its place.
          if (state.slow || state.failure !== undefined) {
            page.setOverlay(null);
            page.closeModal();
          }
          setScreen((now) => (now.kind === "Reaching" ? { ...now, state } : now));
        }
      },
      onRejected: reject,
      onOpened: (opened) => {
        const before = over;
        over = "Opened";
        const shown = latest.current;
        const { ready } = opened;
        const isOther =
          shown?.catalog.server.machineIdentifier !== ready.catalog.server.machineIdentifier;
        // Another tab has moved Home. This one stays where its viewer is.
        if (before === "Opened" && isOther) return;
        if (before === "Fresh" || isOther) {
          watch.stop();
          const linked = Route.server(currentRoute());
          show(token, opened);
          // `show` leaves what was open on the server that is gone, so say why.
          if (linked !== undefined && linked === shown?.catalog.server.machineIdentifier)
            notices.say("Address", linkUnreachable);
          return;
        }
        setMissing(opened.notice);
        setScreen((current) => {
          if (current.kind !== "Ready" || current.ready.session.token !== token) return current;
          // What was read before the viewer's latest change must not undo it.
          const catalog = CatalogCache.refreshed(current.ready.catalog, ready.catalog, {
            pinsChanged: edits.pins !== since.pins,
            watchlistChanged: edits.watchlist !== since.watchlist,
            removed: edits.removed,
          });
          const { visited } = current.ready;
          const servers = before === "Opened" ? current.ready.servers : ready.servers;
          return {
            kind: "Ready",
            ready: { ...ready, catalog, visited, servers },
            freshness: "Live",
          };
        });
        if (cached !== undefined) watch.started(cached);
        if (ready.catalog.watchlist === undefined) void readWatchlist(ready);
        addServers(token, opened.everyServer);
      },
    });
  }

  /** Waits for Plex to approve `pin`, then opens the account it was approved for. */
  async function awaitApproval(client: WebClient, pin: Pin) {
    const abort = new AbortController();
    approval.current = abort;
    setScreen({ kind: "Linking", client, pin });
    const token = await runCancellable(client.waitForToken(pin.id), abort.signal);
    if (token === undefined) return;
    if (Result.isFailure(token)) setScreen({ kind: "Connect", error: Problem.of(token.failure) });
    else connect(client, token.success, "Fresh");
  }

  /** Back from Plex's page: opens the account, or the sign-in again for a viewer who turned back. */
  async function comeBack({ id, code }: PendingAuth) {
    const client = makeClient(Endpoints.live());
    const token = await runResult(client.waitForToken(id, { code, timeoutMs: comeBackMs }));
    if (Result.isSuccess(token)) return connect(client, token.success, "Fresh");
    const { failure } = token;
    setScreen({
      kind: "Connect",
      error: failure instanceof PinExpired ? null : Problem.of(failure),
    });
  }

  async function signIn(endpoints: Endpoints) {
    if (signingIn) return;
    setSigningIn(true);
    if (endpoints.kind === "Live") {
      const problem = await PlexSignIn.go();
      if (problem === undefined) return;
      setSigningIn(false);
      return setScreen({ kind: "Connect", error: problem });
    }
    const client = makeClient(endpoints);
    const pin = await runResult(client.createPin());
    setSigningIn(false);
    if (Result.isFailure(pin))
      return setScreen({ kind: "Connect", error: Problem.of(pin.failure) });
    await awaitApproval(client, pin.success);
  }

  // A PIN ahead of time, so that Sign in with Plex goes to Plex's page at once.
  const isSignedOut = screen.kind === "Connect";
  useEffect(() => {
    if (!isSignedOut) return PlexSignIn.drop();
    if (EmulatorSwitch.offered(window.location.search) !== undefined) return;
    PlexSignIn.prefetch();
    return PlexSignIn.watchBack(() => {
      setSigningIn(false);
      PlexSignIn.prefetch();
    });
  }, [isSignedOut]);

  // A network that is back, or a viewer who is, need not sit out the wait.
  useEffect(() => {
    // A server that is gone has tries of its own. The start's are over then, or are those.
    const again = (options?: { readonly restart: true }) => {
      const home = latest.current?.catalog.server.machineIdentifier;
      const isGone = home !== undefined && watch.standing(home).kind !== "Answers";
      watch.again(options);
      if (!isGone) reach.current?.again(options);
    };
    const online = () => again({ restart: true });
    const visible = () => {
      if (document.visibilityState === "visible") again();
    };
    window.addEventListener("online", online);
    document.addEventListener("visibilitychange", visible);
    return () => {
      window.removeEventListener("online", online);
      document.removeEventListener("visibilitychange", visible);
    };
  }, []);

  // What Plex confirms of Home's server becomes the next reload's first frame.
  useEffect(() => {
    if (screen.kind !== "Ready" || screen.freshness !== "Live") return;
    const { ready } = screen;
    const { server } = ready.catalog;
    // The next start opens Home's server again, and names it and the viewer while it waits. That
    // is not the one on screen while a link has led to another, or another tab has chosen one.
    const chosen = Storage.server();
    if (chosen !== undefined && chosen !== server.machineIdentifier) return;
    if (CatalogCache.save(ready) === "NotSignedIn") return;
    Storage.saveServer(server.machineIdentifier);
    const { title, uuid } = ready.session.user;
    Storage.saveRemembered({ user: title, server: server.name, uuid });
  }, [screen]);

  // Boot only, once: later screens never re-read the saved session.
  const booted = useRef(false);
  useEffect(() => {
    if (booted.current) return;
    booted.current = true;
    const saved = savedSession();
    if (saved !== undefined) {
      const client =
        screen.kind === "Ready"
          ? screen.ready.client
          : screen.kind === "Reaching"
            ? screen.client
            : makeClient(endpointsOf(saved));
      return connect(client, saved.token, screen.kind === "Ready" ? "Cached" : "Fresh");
    }
    const pending = PendingAuth.saved();
    if (pending === undefined) return;
    PendingAuth.clear();
    void comeBack(pending);
  }, []);

  /** Another Plex Home profile's token: sign in again as that profile, on its own servers. */
  function openProfile(client: WebClient, token: string, profile?: string) {
    leave();
    Storage.saveServer(null);
    Storage.saveRemembered(null);
    Storage.switchCatalog(profile, SessionFingerprint.of(token));
    write(Route.home, "replace");
    notices.clear();
    setMissing(null);
    connect(client, token, "Fresh");
  }

  /** Opens another profile, or resolves to why Plex refused, unless that `isOver` by then. */
  async function switchProfile(
    client: WebClient,
    token: string,
    user: HomeUser,
    pin?: string,
    isOver: () => boolean = () => false,
  ) {
    const result = await runResult(client.home.switchUser({ token }, user, pin));
    if (isOver()) return undefined;
    if (Result.isFailure(result))
      return result.failure instanceof HomePinRejected
        ? Problem.of(result.failure)
        : Problem.of(result.failure, { before: "The profile did not change." });
    openProfile(client, result.success, user.uuid);
    return undefined;
  }

  /** The tries to get to Home's server, whoever makes them. */
  const tries = () => {
    const home = latest.current?.catalog.server.machineIdentifier;
    return (home === undefined ? undefined : watch.triesFor(home)) ?? reach.current;
  };

  return {
    screen,
    /** Whether the servers of the pages on screen are there. */
    watch,
    missing,
    dismissMissing: () => setMissing(null),
    /** Whether a PIN is on its way. */
    signingIn,
    edits,
    /** What this account has read stays in this browser until it signs out, without its tokens. */
    pageDisk: (client: WebClient, token: string) =>
      PageDisk.open(pagesOwner(client.ctx.endpoints, token), () => {
        const { servers = [], visited, catalog } = latest.current ?? {};
        const opened = [catalog, ...(visited?.values() ?? [])];
        return [
          token,
          ...servers.map((server) => server.accessToken),
          ...opened.flatMap((known) => known?.server.accessToken ?? []),
        ];
      }),
    /** The account on screen right now, to drop answers for one since left. */
    current: () => latest.current,
    /** Every server of the account, once the slowest has answered or timed out. */
    everyServer: () => everyServer.current,
    signIn,
    cancelSignIn: () => {
      approval.current?.abort();
      PendingAuth.clear();
      notices.clear();
      setScreen({ kind: "Connect", error: null });
    },

    signOut: () => {
      leave();
      reach.current?.stop();
      watch.stop();
      forget();
      write(Route.home, "replace");
      notices.clear();
      setMissing(null);
      setScreen({ kind: "Connect", error: null });
    },

    /** The viewer went to another page before anything answered. It can be on another server. */
    followAddress: (client: WebClient, token: string) => {
      const now = Route.server(currentRoute()) ?? Storage.server();
      if (now !== wanted.current) connect(client, token, "Fresh");
    },

    openProfile,
    switchProfile,

    /** Changes what is known of the owner's server, whether it is Home's or was visited. */
    changeCatalog: (owner: Owner, update: (catalog: Catalog) => Catalog) =>
      change(owner.token, (ready) =>
        owns(ready, owner) ? Ready.change(ready, owner.machineIdentifier, update) : ready,
      ),

    /** What Home opens with next time, besides what its own server says. */
    ...kept,

    /** Changes what belongs to the account, on whichever server it shows. */
    changeAccount: (token: string, update: (catalog: Catalog) => Catalog) =>
      change(token, (ready) => Ready.changeAll(ready, update)),

    /** What a page on another server opens with, and then all that was read. Home stays. */
    visit: (token: string, { catalog, notice }: Pick<Read, "catalog"> & Partial<Read>) => {
      if (notice !== undefined && page.latestServer() === catalog.server.machineIdentifier)
        setMissing(notice);
      change(token, (ready) => Ready.visit(ready, catalog));
    },

    /** The viewer chose this server for Home, now and at the next start. */
    moveHome: (token: string, { catalog, notice }: Read) => {
      Storage.saveServer(catalog.server.machineIdentifier);
      setMissing(notice);
      change(token, (ready) => Ready.moveHome(ready, catalog));
    },

    /** What the viewer can do while a server does not answer. */
    reachActions: (client: WebClient, token: string): ReachActions => ({
      onTryAgain: () => tries()?.again(),
      onChoosing: (choosing) => {
        // Whoever closes the list no longer waits for what they picked from it.
        if (!choosing) page.begin();
        tries()?.hold(choosing);
      },
      onOpenServer: async ({ machineIdentifier }) => {
        const turn = page.begin();
        const outcome = await openAccount(client, token, {
          preferred: machineIdentifier,
          tries: 1,
        });
        // The viewer has left the list, or signed out.
        if (turn.isOver() || Storage.session()?.token !== token) return true;
        if (outcome.kind === "Failed") return false;
        reach.current?.stop();
        watch.stop();
        if (outcome.kind === "Rejected") reject();
        else show(token, outcome.value);
        return true;
      },
      onSwitchProfile: (user, pin) => {
        const turn = page.begin();
        // The viewer has left the list, or signed out.
        const isOver = () => turn.isOver() || Storage.session()?.token !== token;
        return switchProfile(client, token, user, pin, isOver);
      },
    }),
  };
}

export type Account = ReturnType<typeof useAccount>;
