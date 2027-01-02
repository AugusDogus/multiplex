/** Moving between pages, with the address kept in step. */
import type { Problem } from "../client/problem";
import { write } from "./addressBar";
import type { Ready } from "./catalogCache";
import { idle, type Page, routeOf, type Stage, type View } from "./page";
import type { RoomSeats } from "./roomSeats";
import { Route } from "./router";
import type { Notices } from "./useNotice";
import { runViewTransition } from "./viewTransition";

/** Pages that take the whole window appear at once; the others blend into each other. */
const fillsWindow = ({ kind }: Stage) =>
  kind === "Playing" || kind === "Listening" || kind === "Together" || kind === "Photo";

/** So does Search, whose field gets the cursor in the same press. */
const isSearch = (view: View, stage: Stage) => view.kind === "Search" && stage.kind === "None";

/** The address of a page on `server`. Music goes on from its own, wherever the viewer looks. */
const addressOf = (view: View, stage: Stage, server: string) =>
  Route.on(routeOf(view, stage), stage.kind === "Listening" ? stage.server : server);

export function navigation({ catalog }: Ready, page: Page, seats: RoomSeats, notices: Notices) {
  /** The server of the page on screen. */
  const here = catalog.server.machineIdentifier;
  /** Shows a view and stage together, ending whatever the old stage held open. */
  function settle(view: View, stage: Stage, server: string = here) {
    seats.moveOn(page.latestStage(), stage);
    page.place(view, stage, server);
  }

  /** In-app navigation: one Back step per page. */
  function go(
    view: View,
    stage: Stage = idle,
    mode: "push" | "replace" = "push",
    /** The server that the page is on, when it is another than the one on screen. */
    server: string = here,
  ) {
    const update = () => settle(view, stage, server);
    page.begin();
    if (fillsWindow(page.stage) || fillsWindow(stage) || isSearch(view, stage)) update();
    else runViewTransition(update);
    write(addressOf(view, stage, server), mode);
  }

  /** Puts the address of what is on screen back in the address bar. */
  const restoreAddress = (view: View = page.view, stage: Stage = page.latestStage()) =>
    write(addressOf(view, stage, here), "replace");

  return {
    settle,
    go,
    restoreAddress,

    /** Open a top-level destination from the header, palette or a shelf. */
    open: (view: View) => go(view),

    /** Close the top page: step Back when this tab came from one, else land on the view. */
    back: (fallback: View = page.view) => {
      const { history } = window;
      // The player of a room lies over the room's lobby, which goes with it.
      const steps = Route.roomStep(history.state) === "Player" ? 2 : 1;
      if (Route.depth(history.state) >= steps) return history.go(-steps);
      const land = () => go(fallback, idle, "replace");
      if (steps === 1) return land();
      window.addEventListener("popstate", land, { once: true });
      history.back();
    },

    /** An address that did not open: the viewer stays on `view`, with why. */
    stay: (problem: Problem, view: View = page.view) => {
      notices.say("Address", problem);
      settle(view, idle);
      restoreAddress(view, idle);
    },
  };
}

export type Navigation = ReturnType<typeof navigation>;
