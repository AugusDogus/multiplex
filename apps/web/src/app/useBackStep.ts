import { useEffect, useRef } from "react";
import { Route } from "./router";

const isStep = (state: unknown) =>
  typeof state === "object" && state !== null && Reflect.get(state, "mpxStep") === true;

/**
 * While `isOpen`, Back leads out of it instead of off the page, by a step of its own in the history.
 * Whatever closes it takes that step away again. `leave` does so first, for something that goes to
 * another page afterwards.
 */
export function useBackStep(isOpen: boolean, onBack: () => void) {
  const latest = useRef(onBack);
  latest.current = onBack;
  const left = useRef<(() => void) | undefined>(undefined);

  useEffect(() => {
    if (!isOpen) return;
    const { history } = window;
    history.pushState({ ...Route.state(Route.depth(history.state) + 1), mpxStep: true }, "");
    const capture = { capture: true } as const;
    let isClosed = false;
    function listener(event: PopStateEvent) {
      // The page under it stays as it is.
      event.stopImmediatePropagation();
      window.removeEventListener("popstate", listener, capture);
      if (!isClosed) latest.current();
      left.current?.();
      left.current = undefined;
    }
    window.addEventListener("popstate", listener, capture);
    return () => {
      isClosed = true;
      // Another page has taken the place of the step, or Back has left it already.
      if (isStep(history.state)) history.back();
      else window.removeEventListener("popstate", listener, capture);
    };
  }, [isOpen]);

  return {
    back: () => window.history.back(),
    leave: () =>
      new Promise<void>((done) => {
        if (!isStep(window.history.state)) return done();
        left.current = done;
        window.history.back();
      }),
  };
}
