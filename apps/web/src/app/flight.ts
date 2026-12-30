/** Telling a list that is scrolled to be read from one that is flying by. */
import { createContext } from "react";

/** How many windows a second pass before nobody can read what does. */
const passing = 3;
/** How long the list has to be quiet to have landed, if it did not slow down first. */
const quietMs = 150;

export function makeFlight(clock: () => number = () => performance.now()) {
  let last: { readonly top: number; readonly at: number } | undefined;
  let isFlying = false;
  let timer: ReturnType<typeof setTimeout> | undefined;
  const listeners = new Set<() => void>();
  const waiting = new Set<() => void>();

  function set(next: boolean) {
    if (isFlying === next) return;
    isFlying = next;
    for (const listener of listeners) listener();
    if (isFlying) return;
    const landed = [...waiting];
    waiting.clear();
    for (const run of landed) run();
  }

  return {
    isFlying: () => isFlying,
    subscribe: (listener: () => void) => {
      listeners.add(listener);
      return () => void listeners.delete(listener);
    },
    /** The list is at `top` now, in a window of `height`. */
    moved: (top: number, height: number) => {
      const at = clock();
      // Where a page opens is no movement.
      if (last !== undefined && height > 0) {
        const seconds = Math.max(at - last.at, 1) / 1000;
        set(Math.abs(top - last.top) / height / seconds > passing);
      }
      last = { top, at };
      clearTimeout(timer);
      if (isFlying) timer = setTimeout(() => set(false), quietMs);
    },
    /** Runs `run` now, or once the list has landed; what it returns stops the wait for that. */
    onceLanded: (run: () => void): (() => void) | undefined => {
      if (!isFlying) {
        run();
        return undefined;
      }
      waiting.add(run);
      return () => void waiting.delete(run);
    },
    stop: () => {
      clearTimeout(timer);
      waiting.clear();
    },
  };
}
export type Flight = ReturnType<typeof makeFlight>;

/** Set by a long list for the cards in it. */
export const FlightContext = createContext<Flight | undefined>(undefined);
