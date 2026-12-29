/** How far down each page was read. The page area scrolls, not the window, so no browser keeps it. */
import { useLayoutEffect, useRef } from "react";

/** How long a page that is still loading may take to grow to where it was left. */
const patienceMs = 3000;

/**
 * A page opens at its top, and Back and Forward return to where it was left. `page` is its address,
 * or undefined while something covers the page and leaves it as it is.
 */
export function useScrollPlace(page: string | undefined) {
  const area = useRef<HTMLElement>(null);
  const places = useRef(new Map<string, number>());
  const isReturning = useRef(false);
  /** The address that Back or Forward asked for, until its page is drawn. */
  const asked = useRef<string>(undefined);
  const latest = useRef(page);
  if (page !== undefined) latest.current = page;
  const shown = latest.current;

  // A layout effect, so that it hears of Back before the effect that draws the page for it.
  useLayoutEffect(() => {
    const listener = () => {
      asked.current = `${window.location.pathname}${window.location.search}`;
    };
    window.addEventListener("popstate", listener);
    return () => window.removeEventListener("popstate", listener);
  }, []);

  useLayoutEffect(() => {
    const box = area.current;
    if (box === null || shown === undefined) return;
    const place = asked.current === shown ? (places.current.get(shown) ?? 0) : 0;
    asked.current = undefined;
    box.scrollTop = place;
    if (box.scrollTop >= Math.floor(place)) return;

    // The rest of the page is still on its way. Whoever moves it meanwhile decides.
    isReturning.current = true;
    const until = performance.now() + patienceMs;
    let frame = requestAnimationFrame(function again() {
      box.scrollTop = place;
      if (box.scrollTop >= Math.floor(place) || performance.now() > until) return stop();
      frame = requestAnimationFrame(again);
    });
    const moves = ["wheel", "pointerdown", "touchstart", "keydown"] as const;
    function stop() {
      isReturning.current = false;
      cancelAnimationFrame(frame);
      for (const move of moves) window.removeEventListener(move, stop);
    }
    for (const move of moves) window.addEventListener(move, stop, { passive: true });
    return stop;
  }, [shown]);

  return {
    ref: area,
    onScroll: () => {
      if (area.current !== null && shown !== undefined && !isReturning.current)
        places.current.set(shown, area.current.scrollTop);
    },
  };
}
