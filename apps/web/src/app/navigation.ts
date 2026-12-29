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

export function navigation({ catalog }: Ready, page: Page, seats: RoomSeats, notices: Notices) {
  const here = catalog.server.machineIdentifier;

  /** Shows a view and stage together, ending whatever the old stage held open. */
  function settle(view: View, stage: Stage) {
    seats.moveOn(page.latestStage(), stage);
    page.place(view, stage);
  }

  /** In-app navigation: one Back step per page. */
  function go(
    view: View,
    stage: Stage = idle,
    mode: "push" | "replace" = "push",
    /** Another server that the page is on; `show` swaps it in, in the same render. */
    elsewhere?: { readonly server: string; readonly show: () => void },
  ) {
    const update = () => {
      elsewhere?.show();
      settle(view, stage);
    };
    page.begin();
    if (fillsWindow(page.stage) || fillsWindow(stage)) update();
    else runViewTransition(update);
    write(Route.on(routeOf(view, stage), elsewhere?.server ?? here), mode);
  }

  /** Puts the address of what is on screen back in the address bar. */
  const restoreAddress = (view: View = page.view, stage: Stage = page.latestStage()) =>
    write(Route.on(routeOf(view, stage), here), "replace");

  return {
    settle,
    go,
    restoreAddress,

    /** Open a top-level destination from the header, palette or a shelf, at the top of the page. */
    open: (view: View) => {
      go(view);
      window.scrollTo({ top: 0 });
    },

    /** Close the top page: step Back when this tab came from one, else land on the view. */
    back: (fallback: View = page.view) => {
      if (Route.depth(window.history.state) > 0) window.history.back();
      else go(fallback, idle, "replace");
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
