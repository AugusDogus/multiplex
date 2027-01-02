/** Pages on the account's other servers, and choosing the server that Home is on. */
import { Result } from "effect";
import { useRef } from "react";
import { flushSync } from "react-dom";
import { isAwaited } from "../client/access";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import { type Described, Problem } from "../client/problem";
import type { Account } from "./account";
import { Ready } from "./catalogCache";
import type { ServerCatalog } from "./Home";
import type { ItemPages } from "./items";
import type { LibraryRoute } from "./LibraryView";
import { deadLink, linkUnreachable } from "./linkProblems";
import type { Navigation } from "./navigation";
import { loadServer, type Read } from "./openAccount";
import { home, idle, type Page, type Stage, type Turn, type View, viewOf } from "./page";
import type { PageCaches } from "./pageCache";
import { type Found, Palette } from "./palette";
import type { Route } from "./router";
import { runResult } from "./run";
import { partialCatalog, type SectionsByServer } from "./serverLibraries";
import { isGone } from "./serverWatch";
import type { Notices } from "./useNotice";

/** A server that was read this recently is not read again when a page on it opens. */
const freshMs = 30_000;

/** Only all of a server says whether it has Live TV, and which library is the first of a kind. */
const isEnough = (view: View, catalog: ServerCatalog | undefined) =>
  view.kind !== "Library" || catalog?.partial !== true;

/** Of a server that has said nothing of its libraries yet. */
const nothing = { sections: [] };

type Answer<A> = Promise<Result.Result<A, Described>>;

export function useServerPages(
  /** As it is for Home. */
  atHome: Ready,
  account: Account,
  page: Page,
  nav: Navigation,
  items: ItemPages,
  caches: PageCaches,
  sections: SectionsByServer,
  notices: Notices,
) {
  const { client, session, servers } = atHome;
  const { token } = session;
  const here = Ready.at(atHome, page.server).catalog.server;
  const homeServer = atHome.catalog.server;
  const isOnScreen = (machineIdentifier: string) => machineIdentifier === here.machineIdentifier;
  const serverOf = (machineIdentifier: string) =>
    servers.find((s) => s.machineIdentifier === machineIdentifier);
  const isSignedIn = () => account.current()?.session.token === token;
  /** When each server was last read behind a page on it, or that it is being read. */
  const reads = useRef(new Map<string, "Reading" | number>());

  /** What `view` can open with right now, without asking the server. */
  function known(server: VerifiedServer, view: View): ServerCatalog | undefined {
    const { machineIdentifier } = server;
    const listed = sections.get(machineIdentifier);
    const partial = listed?.kind === "Loaded" ? partialCatalog(server, listed) : undefined;
    const opened = Ready.catalogOf(atHome, machineIdentifier);
    const catalog = opened?.partial === true ? (partial ?? opened) : (opened ?? partial);
    return isEnough(view, catalog) ? catalog : undefined;
  }

  /** As little as `view` can open with, for a server that nothing is known of. */
  async function ask(server: VerifiedServer, view: View): Answer<ServerCatalog> {
    if (view.kind === "Library")
      return Result.map(await runResult(loadServer(client, server)), ({ catalog }) => catalog);
    const listed = await runResult(client.sections(server));
    return Result.map(listed, (all) => partialCatalog(server, { sections: all }));
  }

  /**
   * Reads all of a server while a page on it is open already. What the viewer changes there
   * meanwhile may not be in the answer, so it is asked again then.
   */
  async function readBehind(server: VerifiedServer) {
    const id = server.machineIdentifier;
    const last = reads.current.get(id);
    if (last === "Reading" || (last !== undefined && performance.now() - last < freshMs)) return;
    reads.current.set(id, "Reading");
    const { reach, details } = caches.of(id);
    const { clock } = details;
    const changes = () => `${clock.version()} ${account.edits.removed.size}`;
    async function read(): Answer<Read> {
      const before = changes();
      const result = await runResult(loadServer(client, server));
      return before === changes() || !isSignedIn() ? result : read();
    }
    const asked = read();
    reach.follow(asked);
    const result = await asked;
    reads.current.delete(id);
    if (!isSignedIn()) return;
    if (Result.isSuccess(result)) {
      reads.current.set(id, performance.now());
      return account.visit(token, result.success);
    }
    if (await isGone(reach, result.failure)) return;
    // Its pages stay, and say themselves what did not come.
    const shown = account.current()?.visited.get(id);
    if (page.latestServer() === id && shown?.partial === true)
      notices.remind(
        "Server",
        Problem.of(result.failure, { before: `Not everything on ${server.name} could be read.` }),
      );
  }

  /** Waits for something that has to be there first, with a spinner in the header. */
  async function waitFor<A>(server: VerifiedServer, asked: Answer<A>) {
    const turn = page.begin();
    const label = `Opening ${server.name}`;
    page.setStatus(label);
    const result = await asked;
    if (!isSignedIn()) return undefined;
    page.setStatus((now) => (now === label ? null : now));
    // Opening anything else meanwhile, such as a library on a third server, wins.
    if (turn.isOver()) return undefined;
    if (Result.isSuccess(result)) {
      notices.settle("Server");
      return result.success;
    }
    notices.say(
      "Server",
      Problem.of(result.failure, {
        before: `${server.name} did not open.`,
        after: `You are still browsing ${here.name}.`,
      }),
    );
    return undefined;
  }

  /** Opens `view`, with `stage` over it, on any server. Home stays on its own. */
  async function visit(machineIdentifier: string, view: View, stage: Stage = idle) {
    const go = () => nav.go(view, stage, "push", machineIdentifier);
    if (isOnScreen(machineIdentifier) || machineIdentifier === homeServer.machineIdentifier)
      return go();
    const server = serverOf(machineIdentifier);
    if (server === undefined) return;
    const catalog = known(server, view) ?? (await waitFor(server, ask(server, view)));
    if (catalog === undefined) return;
    account.visit(token, { catalog });
    go();
    void readBehind(server);
  }

  const pages = {
    /**
     * A server that Home shows from last time, as soon as plex.tv has named it at this start, and
     * the pages know of it.
     */
    connected: async ({ machineIdentifier, name }: VerifiedServer) => {
      const isNamed = (s: VerifiedServer) =>
        s.machineIdentifier === machineIdentifier && !isAwaited(s);
      const turn = page.begin();
      page.setStatus(`Opening ${name}`);
      await Promise.race([client.ctx.access.of(machineIdentifier), account.everyServer()]);
      // The pages are drawn with it a moment later.
      for (let tries = 0; tries < 50 && account.current()?.servers.some(isNamed) !== true; tries++)
        await new Promise((done) => setTimeout(done, 10));
      if (turn.isOver() || !isSignedIn()) return undefined;
      page.setStatus(null);
      const named = account.current()?.servers.find(isNamed);
      if (named === undefined) notices.say("Server", linkUnreachable);
      return named;
    },

    /** Puts Home on another server, and goes there. */
    moveHome: async (machineIdentifier: string) => {
      const server = serverOf(machineIdentifier);
      if (server === undefined || machineIdentifier === homeServer.machineIdentifier) return;
      const visited = Ready.catalogOf(atHome, machineIdentifier);
      const read =
        visited !== undefined && visited.partial !== true
          ? { catalog: visited, notice: null }
          : await waitFor(server, runResult(loadServer(client, server)));
      if (read === undefined) return;
      account.moveHome(token, read);
      // Back returns to a page of the old server, whose address names it. Home names none.
      nav.go(home, idle, "replace", machineIdentifier);
      if (read.catalog === visited) void readBehind(server);
    },

    /** Opens the page of an item on any server. */
    openItem: (item: MediaItem, on: VerifiedServer, list?: readonly MediaItem[]) => {
      const { machineIdentifier } = on;
      if (isOnScreen(machineIdentifier)) return items.open(item, list);
      items.remember(item, on);
      notices.settle("Open");
      const stage: Stage =
        item.type === "photo" ? { kind: "Photo", photo: item, list } : { kind: "Details", item };
      void visit(machineIdentifier, home, stage);
    },

    /** Lets the player open for a title of `server`, which need not be read for that. */
    makeReady: (server: VerifiedServer) => {
      if (Ready.catalogOf(atHome, server.machineIdentifier) === undefined)
        account.visit(token, { catalog: known(server, home) ?? partialCatalog(server, nothing) });
    },

    /** Opens a library on any server. */
    openLibrary: (machineIdentifier: string, library: LibraryRoute) =>
      void visit(machineIdentifier, library),

    /** Opens what goes on on a server of the account's own. */
    openServer: (machineIdentifier: string) =>
      void visit(machineIdentifier, { kind: "Server", tab: "Now" }),

    /** Open a search result, on whichever server has it. */
    openFound: (found: Found) => {
      const { machineIdentifier } = found.server;
      const list =
        "person" in found ? Palette.personPage(found.person) : Palette.collectionPage(found.item);
      page.closeModal();
      if (list !== undefined) void visit(machineIdentifier, list);
      else if ("item" in found) pages.openItem(found.item, found.server);
    },

    /**
     * Go where an address on another server leads: move to that server, then `draw` the page. If it
     * cannot be reached, say so and stay, since the same number here is something else.
     */
    followLink: async (route: Route, machineIdentifier: string, turn: Turn, draw: () => void) => {
      // Never while React is drawing, which could not show the server before `draw` runs.
      await Promise.resolve();
      if (turn.isOver()) return;
      const view = viewOf(route);
      function show(server: VerifiedServer, catalog: ServerCatalog) {
        const stage: Stage =
          route.kind === "Item" || route.kind === "Watch"
            ? { kind: "Opening", ratingKey: route.ratingKey }
            : idle;
        flushSync(() => {
          account.visit(token, { catalog });
          nav.settle(view, stage, machineIdentifier);
        });
        draw();
        if (machineIdentifier !== homeServer.machineIdentifier) void readBehind(server);
      }
      const connected = serverOf(machineIdentifier);
      const already = connected && known(connected, view);
      if (connected && already) return show(connected, already);

      page.setStatus("Opening the server this link is on");
      // Not connected (yet): it may be one that is still answering.
      const server =
        connected ??
        (await account.everyServer()).find((s) => s.machineIdentifier === machineIdentifier);
      if (turn.isOver()) return;
      if (server === undefined) return nav.stay(linkUnreachable);
      const catalog = await ask(server, view);
      if (turn.isOver() || !isSignedIn()) return;
      if (Result.isFailure(catalog))
        return nav.stay(
          deadLink(catalog.failure, server.name, `You are still browsing ${here.name}.`),
        );
      show(server, catalog.success);
    },
  };
  return pages;
}

export type ServerPages = ReturnType<typeof useServerPages>;
