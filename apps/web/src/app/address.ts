/** Drawing what the address bar names: at the start, on Back and Forward, and when it is gone. */
import { Result } from "effect";
import { useEffect, useLayoutEffect, useRef, useSyncExternalStore } from "react";
import { MediaKind } from "../client/library";
import { Problem } from "../client/problem";
import { currentRoute, write } from "./addressBar";
import type { Ready } from "./catalogCache";
import type { ItemPages } from "./items";
import { LibraryTabs } from "./LibraryView";
import { deadLink, onHome, unknownPage } from "./linkProblems";
import type { Music } from "./music";
import type { Navigation } from "./navigation";
import { idle, type Page, type Turn, type View, viewOf } from "./page";
import type { Player } from "./playing";
import type { RoomPages } from "./roomPages";
import { isRoom } from "./roomSeats";
import { Route } from "./router";
import type { ServerPages } from "./serverPages";
import { isUnanswered } from "./serverWatch";
import type { Notices } from "./useNotice";
import { pageDrawn } from "./viewTransition";

export function useAddress(
  /** As the page on screen sees it. */
  ready: Ready,
  /** What an address that names no server is on. */
  homeServer: string,
  freshness: "Cached" | "Live",
  page: Page,
  to: {
    readonly nav: Navigation;
    readonly items: ItemPages;
    readonly music: Music;
    readonly player: Player;
    readonly rooms: RoomPages;
    readonly servers: ServerPages;
  },
  notices: Notices,
) {
  const { catalog } = ready;
  const { server } = catalog;
  const { nav, items, rooms } = to;
  /** Whether the address the app opened on has been drawn. */
  const isDrawn = useRef(false);
  /** The page that waits for the server to come back, unless the viewer has asked for something else. */
  const awaited = useRef<Turn>(undefined);

  /**
   * Draw what an address names. Back/Forward pass `none` (the browser already moved); the boot
   * pass uses `replace` so the address ends up canonical. Anything that cannot be opened falls
   * back to the view with a notice, never to a broken page.
   */
  function draw(route: Route | undefined, mode: "replace" | "none") {
    const turn = page.begin();
    if (route === undefined) return nav.stay(unknownPage, viewOf(route));
    const isOver = route.kind === "Item" || route.kind === "Watch" || route.kind === "Room";
    // Pages draw over the current view; Home or a library replaces it.
    const view = isOver ? page.view : viewOf(route);
    const here = server.machineIdentifier;
    // A room is on whichever server it says, and leaves the page under it as it is.
    const on = route.kind === "Room" ? here : (Route.server(route) ?? homeServer);
    const isItem = route.kind === "Item" || route.kind === "Watch";
    if (on !== here && (on !== homeServer || isItem)) {
      // The other servers are not known yet. The address is read again once they are.
      if (freshness === "Cached") isDrawn.current = false;
      else void to.servers.followLink(route, on, turn, () => latest.current(route, mode));
      return;
    }
    if (mode === "replace") write(Route.on(route, on), "replace");
    switch (route.kind) {
      case "Item":
        return void drawItem(route.ratingKey, view, turn);
      case "Watch":
        return void drawPlayer(route.ratingKey, view, turn);
      case "Room":
        if (isRoom(page.latestStage(), route.roomId)) return;
        return void rooms.open(route.roomId, "replace", turn).then((opened) => {
          if (!opened && !turn.isOver()) nav.restoreAddress();
        });
      default:
        return nav.settle(view, idle, on);
    }
  }

  /** The page itself at once, or a skeleton of it: never the one it was opened over. */
  async function drawItem(ratingKey: string, view: View, turn: Turn) {
    const known = items.known(ratingKey);
    if (known !== undefined) return nav.settle(view, items.stageOf(known));
    nav.settle(view, { kind: "Opening", ratingKey });
    const item = await items.resolve(ratingKey);
    if (turn.isOver()) return;
    if (Result.isFailure(item)) {
      // Its skeleton stays, under what is said of the server above the page.
      if (isUnanswered(item.failure) && items.reach.standing() === "Gone") {
        awaited.current = turn;
        return;
      }
      return nav.stay(deadLink(item.failure, server.name, onHome), view);
    }
    nav.settle(view, items.stageOf(item.success));
  }

  const isThere = useSyncExternalStore(
    items.reach.subscribe,
    () => items.reach.standing() === "Answers",
  );
  useEffect(() => {
    const turn = awaited.current;
    if (!isThere || turn === undefined) return;
    awaited.current = undefined;
    if (!turn.isOver()) latest.current(currentRoute(), "replace");
  }, [isThere]);

  async function drawPlayer(ratingKey: string, view: View, turn: Turn) {
    page.setStatus("Opening");
    const item = await items.resolve(ratingKey);
    if (turn.isOver()) return;
    if (Result.isFailure(item)) return nav.stay(deadLink(item.failure, server.name, onHome), view);
    if (item.success.type === "photo") return nav.settle(view, items.stageOf(item.success));
    if (item.success.type === "track") {
      if (!to.music.isPlaying(item.success)) void to.music.play(item.success);
      const { ratingKey: song } = item.success;
      return nav.settle(view, {
        kind: "Listening",
        ratingKey: song,
        server: server.machineIdentifier,
      });
    }
    void to.player.playLinked(item.success, view);
  }

  /** `draw` as of the latest render, for what happens after it. */
  const latest = useRef(draw);
  latest.current = draw;

  useEffect(() => {
    // A page still being drawn would otherwise land on top of the one Back returned to.
    const listener = () => void pageDrawn.then(() => latest.current(currentRoute(), "none"));
    window.addEventListener("popstate", listener);
    return () => window.removeEventListener("popstate", listener);
  }, []);

  // Restore the address once per sign-in, on the first frame the app can draw it. A room waits
  // for the live server list, since it may play from a server the snapshot does not know. Before
  // the first frame, so that a title the snapshot has is on it.
  useLayoutEffect(() => {
    if (isDrawn.current) return;
    const route = currentRoute();
    if (route?.kind === "Room" && freshness === "Cached") return;
    isDrawn.current = true;
    const { modal } = page;
    latest.current(route, "replace");
    // Opened over the skeleton, it stays over the page.
    if (modal.kind === "Palette") page.setModal(modal);
  }, [ready, freshness]);

  // A library the live catalog does not have (removed, or another server's) falls back to the
  // Library's first tab, so the address never names a tab that is not shown.
  const gone = freshness === "Live" ? missingLibrary(ready, page.view) : undefined;
  useEffect(() => {
    if (gone === undefined) return;
    notices.say("Address", Problem.say(gone));
    const { machineIdentifier } = server;
    const first: View = {
      kind: "Library",
      media: null,
      ...(machineIdentifier === homeServer ? {} : { server: machineIdentifier }),
    };
    page.setView(first);
    if (page.latestStage().kind === "None") write(first, "replace");
  }, [gone, page.view]);
}

/** Why the library that `view` names cannot be shown, if it cannot. */
function missingLibrary({ catalog }: Ready, view: View) {
  if (catalog.partial === true) return undefined;
  if (view.kind === "Library" && view.media !== null)
    return LibraryTabs.available(catalog).includes(view.media)
      ? undefined
      : `This server has no ${MediaKind.label(view.media)} library, so you are on its first one.`;
  if (view.kind === "Section" && !LibraryTabs.has(catalog, view.sectionKey))
    return "This server does not have that library, or it is empty, so you are on its first one.";
  return undefined;
}
