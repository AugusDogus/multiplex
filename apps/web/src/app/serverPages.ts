/** Pages on the account's other servers, and choosing the server that Home is on. */
import { Result } from "effect";
import { flushSync } from "react-dom";
import type { VerifiedServer } from "../client/discovery";
import { Problem } from "../client/problem";
import type { Account } from "./account";
import { Ready } from "./catalogCache";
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
import type { Notices } from "./useNotice";

export function serverPages(
  /** As it is for Home. */
  atHome: Ready,
  account: Account,
  page: Page,
  nav: Navigation,
  items: ItemPages,
  caches: PageCaches,
  notices: Notices,
) {
  const { client, session, servers } = atHome;
  const { token } = session;
  const here = Ready.at(atHome, page.server).catalog.server;
  const homeServer = atHome.catalog.server;
  const isOnScreen = (machineIdentifier: string) => machineIdentifier === here.machineIdentifier;

  /** Reads a server, saying so in the header; nothing if it fails or something else was opened. */
  async function read(server: VerifiedServer): Promise<Read | undefined> {
    const turn = page.begin();
    const label = `Opening ${server.name}`;
    page.setStatus(label);
    const result = await runResult(loadServer(client, server));
    if (account.current()?.session.token !== token) return undefined;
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
    if (isOnScreen(machineIdentifier) || machineIdentifier === homeServer.machineIdentifier)
      return nav.go(view, stage, "push", machineIdentifier);
    const server = servers.find((s) => s.machineIdentifier === machineIdentifier);
    if (server === undefined) return;
    const opened = await read(server);
    if (opened === undefined) return;
    account.visit(token, opened);
    nav.go(view, stage, "push", machineIdentifier);
  }

  return {
    /** Puts Home on another server, and goes there. */
    moveHome: async (machineIdentifier: string) => {
      const server = servers.find((s) => s.machineIdentifier === machineIdentifier);
      if (server === undefined || machineIdentifier === homeServer.machineIdentifier) return;
      const opened = await read(server);
      if (opened === undefined) return;
      account.moveHome(token, opened);
      // Back returns to a page of the old server, whose address names it. Home names none.
      nav.go(home, idle, "replace", machineIdentifier);
    },

    /** Opens a library on any server. */
    openLibrary: (machineIdentifier: string, library: LibraryRoute) =>
      void visit(machineIdentifier, library),

    /** Open a search result, on whichever server has it. */
    openFound: (found: Found) => {
      const { machineIdentifier } = found.server;
      const list =
        "person" in found ? Palette.personPage(found.person) : Palette.collectionPage(found.item);
      page.closeModal();
      if (list !== undefined) return void visit(machineIdentifier, list);
      if (!("item" in found)) return;
      const { item } = found;
      if (isOnScreen(machineIdentifier)) return items.open(item);
      caches.of(machineIdentifier).seen.set(item.ratingKey, item);
      const stage: Stage =
        item.type === "photo" ? { kind: "Photo", photo: item } : { kind: "Details", item };
      void visit(machineIdentifier, home, stage);
    },

    /**
     * Go where an address on another server leads: read that server, then `draw` the page. If it
     * cannot be reached, say so and stay, since the same number here is something else.
     */
    followLink: async (route: Route, machineIdentifier: string, turn: Turn, draw: () => void) => {
      page.setStatus("Opening the server this link is on");
      const isLinked = (s: VerifiedServer) => s.machineIdentifier === machineIdentifier;
      // Not connected (yet): it may be one that is still answering.
      const server = servers.find(isLinked) ?? (await account.everyServer()).find(isLinked);
      if (turn.isOver()) return;
      if (server === undefined) return nav.stay(linkUnreachable);
      const ratingKey =
        route.kind === "Item" || route.kind === "Watch" ? route.ratingKey : undefined;
      const [opened, item] = await Promise.all([
        runResult(loadServer(client, server)),
        ratingKey === undefined ? undefined : runResult(client.details(server, ratingKey)),
      ]);
      if (turn.isOver() || account.current()?.session.token !== token) return;
      const failed = (error: { readonly message: string }) =>
        nav.stay(deadLink(error, server.name, `You are still browsing ${here.name}.`));
      if (Result.isFailure(opened)) return failed(opened.failure);
      if (item !== undefined && Result.isFailure(item)) return failed(item.failure);
      if (item !== undefined)
        caches.of(machineIdentifier).seen.set(item.success.ratingKey, item.success);
      flushSync(() => {
        account.visit(token, opened.success);
        // An item keeps its server only while it is open: the page under it is Home.
        nav.settle(
          viewOf(route),
          ratingKey === undefined ? idle : { kind: "Opening", ratingKey },
          machineIdentifier,
        );
      });
      draw();
    },
  };
}

export type ServerPages = ReturnType<typeof serverPages>;
