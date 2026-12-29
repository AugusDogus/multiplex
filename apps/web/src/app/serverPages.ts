/** Moving between the account's servers. */
import { Result } from "effect";
import { flushSync } from "react-dom";
import type { VerifiedServer } from "../client/discovery";
import { Problem } from "../client/problem";
import type { Account } from "./account";
import type { Ready } from "./catalogCache";
import type { ItemPages } from "./items";
import { deadLink, linkUnreachable } from "./linkProblems";
import type { Navigation } from "./navigation";
import { loadAccount, loadCatalog } from "./openAccount";
import { home, idle, type Page, type Stage, type Turn, type View, viewOf } from "./page";
import { type Found, Palette } from "./palette";
import type { Route } from "./router";
import { runResult } from "./run";
import { Storage } from "./storage";
import type { Notices } from "./useNotice";

export function serverPages(
  { client, session, catalog, servers }: Ready,
  account: Account,
  page: Page,
  nav: Navigation,
  items: ItemPages,
  notices: Notices,
) {
  const here = catalog.server;
  const isOnScreen = ({ machineIdentifier }: { readonly machineIdentifier: string }) =>
    machineIdentifier === here.machineIdentifier;
  const load = (server: VerifiedServer) =>
    runResult(loadCatalog(client, server, loadAccount(client, session), catalog.pinned));

  /** Browse another server, on `view` with `stage` over it. */
  async function switchTo(machineIdentifier: string, view: View = home, stage: Stage = idle) {
    const server = servers.find((s) => s.machineIdentifier === machineIdentifier);
    if (!server || isOnScreen(server)) return;
    const { token } = session;
    const turn = page.begin();
    const pinEdits = account.edits.pins;
    const label = `Opening ${server.name}`;
    page.setStatus(label);
    const result = await load(server);
    if (account.current()?.session.token !== token) return;
    page.setStatus((now) => (now === label ? null : now));
    // Opening anything else meanwhile, such as a library on a third server, wins.
    if (turn.isOver()) return;
    if (Result.isFailure(result))
      return notices.say(
        "Server",
        Problem.of(result.failure, {
          before: `${server.name} did not open.`,
          after: `You are still browsing ${here.name}.`,
        }),
      );
    notices.settle("Server");
    Storage.saveServer(machineIdentifier);
    page.seen.clear();
    // The page and its server change together: a section key means nothing on the old server.
    if (stage.kind === "Details") items.remember(stage.item);
    // Back returns to a page of the old server, whose address names it. Home names none.
    const isHome = stage.kind === "None" && view.kind === "Home";
    nav.go(view, stage, isHome ? "replace" : "push", {
      server: machineIdentifier,
      show: () => account.openCatalog(token, result.success, pinEdits),
    });
  }

  return {
    switchTo,

    /** Open a library on any server, switching to that server first when it is another one. */
    openSection: (machineIdentifier: string, sectionKey: string) => {
      const section: View = { kind: "Section", sectionKey };
      if (isOnScreen({ machineIdentifier })) nav.open(section);
      else void switchTo(machineIdentifier, section);
    },

    /** Open a search result, on whichever server has it. */
    openFound: (found: Found) => {
      const { server } = found;
      const list =
        "person" in found ? Palette.personPage(found.person) : Palette.collectionPage(found.item);
      if (list !== undefined && isOnScreen(server)) return nav.open(list);
      if ("item" in found && isOnScreen(server)) return items.open(found.item);
      page.closeModal();
      if (list !== undefined) void switchTo(server.machineIdentifier, list);
      else if ("item" in found)
        void switchTo(server.machineIdentifier, home, { kind: "Details", item: found.item });
    },

    /**
     * Go where an address on another server leads: switch to that server, then `draw` the page.
     * If it cannot be reached, say so and stay, since the same number here is something else.
     */
    followLink: async (route: Route, machineIdentifier: string, turn: Turn, draw: () => void) => {
      page.setStatus("Opening the server this link is on");
      const isLinked = (s: VerifiedServer) => s.machineIdentifier === machineIdentifier;
      // Not connected (yet): it may be one that is still answering.
      const server = servers.find(isLinked) ?? (await account.everyServer()).find(isLinked);
      if (turn.isOver()) return;
      if (server === undefined) return nav.stay(linkUnreachable);
      const pinEdits = account.edits.pins;
      const [opened, item] = await Promise.all([
        load(server),
        route.kind === "Item" || route.kind === "Watch"
          ? runResult(client.details(server, route.ratingKey))
          : undefined,
      ]);
      if (turn.isOver() || account.current()?.session.token !== session.token) return;
      const failed = (error: { readonly message: string }) =>
        nav.stay(deadLink(error, server.name, `You are still browsing ${here.name}.`));
      if (Result.isFailure(opened)) return failed(opened.failure);
      if (item !== undefined && Result.isFailure(item)) return failed(item.failure);
      Storage.saveServer(machineIdentifier);
      page.seen.clear();
      if (item !== undefined) items.remember(item.success);
      flushSync(() => {
        nav.settle(viewOf(route), idle);
        account.openCatalog(session.token, opened.success, pinEdits);
      });
      draw();
    },
  };
}

export type ServerPages = ReturnType<typeof serverPages>;
