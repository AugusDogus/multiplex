/** How far down each page was read. The page area scrolls, not the window, so no browser keeps it. */
import { createContext, useContext, useLayoutEffect, useMemo, useRef } from "react";

/** How long a page that is still loading may take to grow to where it was left. */
const patienceMs = 3000;

/** What was on screen, for a page that knows where that is after its width has changed. */
export type Mark = {
  readonly place: number;
  /** From the top of the page area to the place, in pixels. */
  readonly offset: number;
  readonly columns: number;
  readonly rowHeight: number;
};
export type Marker = {
  readonly mark: () => Mark | undefined;
  /** How far to scroll to it, or undefined where the page looks as it did. */
  readonly topOf: (mark: Mark) => number | undefined;
};

export type ScrollArea = {
  readonly element: () => HTMLElement | null;
  /** Has `marker` asked for the page on screen, until what it returns is called. */
  readonly attach: (marker: Marker) => () => void;
  /** Keeps where the page is now, for one that is about to be left. */
  readonly remember: () => void;
};

const ScrollAreaContext = createContext<ScrollArea | undefined>(undefined);
export const ScrollAreaProvider = ScrollAreaContext.Provider;
export const useScrollArea = () => useContext(ScrollAreaContext);

type Kept = { readonly top: number; readonly mark: Mark | undefined };

/**
 * A page opens at its top, and Back and Forward return to where it was left. `page` is its address,
 * or undefined while something covers the page and leaves it as it is.
 */
export function useScrollPlace(page: string | undefined) {
  const area = useRef<HTMLElement>(null);
  const places = useRef(new Map<string, Kept>());
  const marker = useRef<Marker>(undefined);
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
    const kept = asked.current === shown ? places.current.get(shown) : undefined;
    asked.current = undefined;
    /** Whether the page is as far down as it was left. */
    const isBack = () => {
      const mark = kept?.mark;
      const moved = mark === undefined ? undefined : marker.current?.topOf(mark);
      const place = moved ?? kept?.top ?? 0;
      box.scrollTop = place;
      return box.scrollTop >= Math.floor(place);
    };
    if (isBack()) return;

    // The rest of the page is still on its way. Whoever moves it meanwhile decides.
    isReturning.current = true;
    const until = performance.now() + patienceMs;
    let frame = requestAnimationFrame(function again() {
      if (isBack() || performance.now() > until) return stop();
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

  const remember = useRef(() => {});
  remember.current = () => {
    if (area.current !== null && shown !== undefined && !isReturning.current)
      places.current.set(shown, { top: area.current.scrollTop, mark: marker.current?.mark() });
  };
  const scrollArea = useMemo(
    (): ScrollArea => ({
      element: () => area.current,
      attach: (attached) => {
        marker.current = attached;
        return () => {
          if (marker.current === attached) marker.current = undefined;
        };
      },
      remember: () => remember.current(),
    }),
    [],
  );

  return { scrollArea, box: { ref: area, onScroll: scrollArea.remember } };
}
