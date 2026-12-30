/**
 * The player of a room has a step of its own in the browser's history, above the room's lobby. So
 * Back closes the player as Close does, and the entry says which of the two a reload or Forward is
 * to show. Both have the room's address.
 */
import { useEffect, useRef } from "react";
import { Route } from "./router";

export function useRoomSteps(options: {
  readonly roomId: string;
  /** Whether the player shows, rather than the lobby. */
  readonly isShown: boolean;
  /** Back was pressed in the player. */
  readonly onBack: () => void;
  /** Forward was pressed in the lobby. */
  readonly onForward: () => void;
}) {
  const latest = useRef(options);
  latest.current = options;
  const { isShown } = options;
  /** Where the player's step is, once it has one. */
  const player = useRef<{ readonly depth: number; readonly href: string }>(undefined);

  useEffect(() => {
    if (!isShown) return;
    const { history, location } = window;
    // It is there already after a reload, or when the room went on to another title.
    if (Route.roomStep(history.state) !== "Player")
      history.pushState(Route.state(Route.depth(history.state) + 1, "Player"), "", location.href);
    player.current = { depth: Route.depth(history.state), href: location.href };
  }, [isShown]);

  useEffect(() => {
    const listener = () => {
      const { history } = window;
      const depth = Route.depth(history.state);
      const step = player.current;
      if (Route.roomStep(history.state) === "Player") {
        const route = Route.parse(window.location.href);
        const isHere = route?.kind === "Room" && route.roomId === latest.current.roomId;
        if (isHere && !latest.current.isShown) latest.current.onForward();
      } else if (depth + 1 === step?.depth) {
        // By the address the room has now, which may have gone on to another title.
        history.replaceState(Route.state(depth, "Lobby"), "", step.href);
        if (latest.current.isShown) latest.current.onBack();
      }
    };
    window.addEventListener("popstate", listener);
    return () => window.removeEventListener("popstate", listener);
  }, []);

  /** The player was closed by other means than Back. */
  return function closed() {
    const { history, location } = window;
    if (Route.roomStep(history.state) === "Player") history.back();
    else history.replaceState(Route.state(Route.depth(history.state), "Lobby"), "", location.href);
  };
}
