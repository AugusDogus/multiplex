/** The address bar: the page it names, and naming another. */
import { Route } from "./router";

export const currentRoute = () => Route.parse(window.location.href);

/**
 * Record a route in the address bar. `push` adds a Back step (skipped when already there),
 * `replace` rewrites the current one. Routes whose keys cannot round-trip are not written.
 */
export function write(route: Route, mode: "push" | "replace") {
  const path = Route.format(route);
  if (Route.parse(new URL(path, window.location.origin).href) === undefined) return;
  const depth = Route.depth(window.history.state);
  if (mode === "replace") window.history.replaceState(Route.state(depth), "", path);
  else if (`${window.location.pathname}${window.location.search}` !== path)
    window.history.pushState(Route.state(depth + 1), "", path);
}
