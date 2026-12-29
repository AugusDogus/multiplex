/** The account: signing in, reaching its server, and the catalog that came back. */
import { Result } from "effect";
import { useEffect, useRef, useState } from "react";
import { Auth, type Pin } from "../client/auth";
import { Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import { PinExpired } from "../client/errors";
import type { WebClient } from "../client/index";
import { Problem } from "../client/problem";
import { currentRoute, write } from "./addressBar";
import { CatalogCache, type Ready } from "./catalogCache";
import {
  boot,
  endpointsOf,
  makeClient,
  rejectedSignIn,
  save,
  savedSession,
  type Screen,
} from "./firstScreen";
import type { Catalog } from "./Home";
import { linkUnreachable } from "./linkProblems";
import { openAccount, type Opened, type Unreached } from "./openAccount";
import { home, type Page } from "./page";
import { usePrefetchedPin } from "./prefetchedPin";
import type { ReachActions } from "./Reach";
import { Reaching, reconnect, type Reconnect } from "./reconnect";
import { Route } from "./router";
import { runCancellable, runResult } from "./run";
import { type PendingAuth, Storage } from "./storage";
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
  /** Rating keys removed from Continue Watching. */
  readonly removed: Set<string>;
};

/** Plex has approved the PIN before it sends the viewer back, so the wait is only for its answer. */
const comeBackMs = 2_000;

const storageBlocked = Problem.say(
  "This browser does not let Multiplex save anything, and signing in needs that. Allow site data for this page, then try again.",
);

export function useAccount(page: Page, notices: Notices) {
  const [screen, setScreen] = useState<Screen>(boot);
  /** How the tries to reach the server go, while what was here last time shows. */
  const [reaching, setReaching] = useState<Reaching<Unreached> | null>(null);
  /** What the server or Plex left out of the pages, apart from anything the viewer did. */
  const [missing, setMissing] = useState<Problem | null>(null);
  const [signingIn, setSigningIn] = useState(false);
  const takePin = usePrefetchedPin(screen.kind === "Connect");
  /** The wait for a PIN to be approved. */
  const approval = useRef<AbortController | null>(null);
  /** The tries to open the account, until one does or the sign-in is refused. */
  const reach = useRef<Reconnect | null>(null);
  /** Every server of the account, once the slowest has answered or timed out. */
  const everyServer = useRef<Promise<readonly VerifiedServer[]>>(Promise.resolve([]));
  const latest = useRef<Ready | undefined>(undefined);
  latest.current = screen.kind === "Ready" ? screen.ready : undefined;
  const [edits] = useState<Edits>(() => ({ pins: 0, watchlist: 0, removed: new Set() }));

  /** Browse now on one server; the account's others join the list when they have answered. */
  function addServers(token: string, servers: Promise<readonly VerifiedServer[]>) {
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
    page.seen.clear();
    page.uncover();
  }

  function reject() {
    leave();
    Storage.forget();
    setReaching(null);
    setScreen({ kind: "Connect", error: rejectedSignIn });
  }

  /** Everything Plex said, in place of whatever was on screen. */
  function show(token: string, { ready, notice, everyServer: servers }: Opened) {
    const shown = latest.current?.catalog.server.machineIdentifier;
    // The numbers in a link to another server mean nothing on this one.
    const linked = Route.server(currentRoute());
    if (linked !== undefined && linked !== ready.catalog.server.machineIdentifier)
      page.setView(home);
    // Another server than the one on screen: its pages and items mean nothing here.
    if (shown !== undefined && shown !== ready.catalog.server.machineIdentifier) {
      page.seen.clear();
      page.uncover();
      page.setView(home);
      write(Route.home, "replace");
    }
    setMissing(notice);
    setScreen({ kind: "Ready", ready, freshness: "Live" });
    addServers(token, servers);
  }

  /**
   * Opens the account, trying again until it does. `Cached` keeps what was here last time on
   * screen meanwhile and swaps the live catalog in silently; `Fresh` has nothing to show yet.
   */
  function connect(client: WebClient, token: string, over: "Fresh" | "Cached") {
    reach.current?.stop();
    setReaching(null);
    if (over === "Fresh") {
      // Kept before anything answers: the sign-in is good, whatever the server does.
      save(client.ctx.endpoints, token);
      setScreen({ kind: "Reaching", client, token, state: Reaching.first });
    }
    let since = { pins: edits.pins, watchlist: edits.watchlist };
    reach.current = reconnect<Opened, Unreached>({
      attempt: (tries, signal) => {
        since = { pins: edits.pins, watchlist: edits.watchlist };
        const last = Storage.server();
        // What is on screen already is on the last server, so only a fresh start follows a link.
        const linked = over === "Fresh" ? Route.server(currentRoute()) : undefined;
        const preferred = linked ?? last;
        return openAccount(client, token, { preferred, otherwise: last, tries, signal });
      },
      onChange: (state) => {
        if (over === "Cached") setReaching(state);
        else setScreen((now) => (now.kind === "Reaching" ? { ...now, state } : now));
      },
      onRejected: reject,
      onOpened: (opened) => {
        setReaching(null);
        const shown = latest.current;
        const { ready } = opened;
        if (
          over === "Fresh" ||
          shown?.catalog.server.machineIdentifier !== ready.catalog.server.machineIdentifier
        ) {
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
          return { kind: "Ready", ready: { ...ready, catalog }, freshness: "Live" };
        });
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

  /** A new PIN, or why there is none. */
  async function newPin(client: WebClient, strong: boolean) {
    setSigningIn(true);
    const pin = await runResult(client.createPin({ strong }));
    setSigningIn(false);
    return Result.map(pin, (created) => ({ client, pin: created }));
  }

  async function signIn(endpoints: Endpoints) {
    if (signingIn) return;
    const isLive = endpoints.kind === "Live";
    let asked = isLive ? takePin() : undefined;
    if (asked instanceof Promise) {
      setSigningIn(true);
      asked = await asked;
      setSigningIn(false);
    }
    if (asked === undefined) {
      const created = await newPin(makeClient(endpoints), isLive);
      if (Result.isFailure(created))
        return setScreen({ kind: "Connect", error: Problem.of(created.failure) });
      asked = created.success;
    }
    const { client, pin } = asked;
    if (!isLive) return awaitApproval(client, pin);

    // Plex's page sends the viewer back to this address, where the PIN has to be known.
    if (!Storage.savePendingAuth({ id: pin.id, code: pin.code }))
      return setScreen({ kind: "Connect", error: storageBlocked });
    setSigningIn(true);
    window.location.assign(Auth.oauthUrl(client.ctx, pin, window.location.href));
  }

  // The browser's Back button can bring this page back as it was left.
  useEffect(() => {
    const shown = (event: PageTransitionEvent) => {
      if (!event.persisted) return;
      Storage.savePendingAuth(null);
      setSigningIn(false);
    };
    window.addEventListener("pageshow", shown);
    return () => window.removeEventListener("pageshow", shown);
  }, []);

  // A network that is back, or a viewer who is, need not sit out the wait.
  useEffect(() => {
    const online = () => reach.current?.again({ restart: true });
    const visible = () => {
      if (document.visibilityState === "visible") reach.current?.again();
    };
    window.addEventListener("online", online);
    document.addEventListener("visibilitychange", visible);
    return () => {
      window.removeEventListener("online", online);
      document.removeEventListener("visibilitychange", visible);
    };
  }, []);

  // Every catalog Plex confirms becomes the next reload's first frame.
  useEffect(() => {
    if (screen.kind !== "Ready" || screen.freshness !== "Live") return;
    const { ready } = screen;
    // The next start opens this server again, and names it and the viewer while it waits.
    if (CatalogCache.save(ready) === "NotSignedIn") return;
    const { server } = ready.catalog;
    Storage.saveServer(server.machineIdentifier);
    Storage.saveRemembered({ user: ready.session.user.title, server: server.name });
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
    const pending = Storage.pendingAuth();
    if (pending === undefined) return;
    Storage.savePendingAuth(null);
    void comeBack(pending);
  }, []);

  return {
    screen,
    reaching,
    missing,
    dismissMissing: () => setMissing(null),
    /** Whether a PIN is on its way. */
    signingIn,
    edits,
    /** The account and server on screen right now, to drop answers for ones since left. */
    current: () => latest.current,
    /** Every server of the account, once the slowest has answered or timed out. */
    everyServer: () => everyServer.current,
    signIn,
    cancelSignIn: () => {
      approval.current?.abort();
      Storage.savePendingAuth(null);
      notices.clear();
      setScreen({ kind: "Connect", error: null });
    },

    signOut: () => {
      leave();
      reach.current?.stop();
      setReaching(null);
      Storage.forget();
      write(Route.home, "replace");
      page.setView(home);
      notices.clear();
      setMissing(null);
      setScreen({ kind: "Connect", error: null });
    },

    /** Another Plex Home profile's token: sign in again as that profile, on its own servers. */
    openProfile: (client: WebClient, token: string) => {
      leave();
      Storage.saveServer(null);
      Storage.saveRemembered(null);
      Storage.clearCachedCatalog();
      write(Route.home, "replace");
      page.setView(home);
      notices.clear();
      setMissing(null);
      connect(client, token, "Fresh");
    },

    /** Changes the catalog on screen, if it is still one that `applies`. */
    changeCatalog: (applies: (ready: Ready) => boolean, change: (catalog: Catalog) => Catalog) =>
      setScreen((now) =>
        now.kind === "Ready" && applies(now.ready)
          ? { ...now, ready: { ...now.ready, catalog: change(now.ready.catalog) } }
          : now,
      ),

    /** Shows another server's catalog, read since the pins had changed `pinEdits` times. */
    openCatalog: (
      token: string,
      opened: { readonly catalog: Catalog; readonly notice: Problem | null },
      pinEdits: number,
    ) => {
      setMissing(opened.notice);
      setScreen((now) => {
        if (now.kind !== "Ready" || now.ready.session.token !== token) return now;
        // Pins changed while the catalog loaded stay as they are shown.
        const { pinned } = edits.pins === pinEdits ? opened.catalog : now.ready.catalog;
        const catalog = { ...opened.catalog, pinned };
        return { kind: "Ready", ready: { ...now.ready, catalog }, freshness: "Live" };
      });
    },

    /** What the viewer can do while a server does not answer. */
    reachActions: (client: WebClient, token: string): ReachActions => ({
      onTryAgain: () => reach.current?.again(),
      onChoosing: (choosing) => {
        // Whoever closes the list no longer waits for the server they picked from it.
        if (!choosing) page.begin();
        reach.current?.hold(choosing);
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
        setReaching(null);
        if (outcome.kind === "Rejected") reject();
        else show(token, outcome.value);
        return true;
      },
    }),
  };
}

export type Account = ReturnType<typeof useAccount>;
