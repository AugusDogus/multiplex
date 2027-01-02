import { type RefObject, useEffect, useState } from "react";

/** How far the viewer scrolls one way before it counts: a finger is never quite still. */
const meantPx = 12;

/**
 * Whether the bar at the top of a page is out of the way: it goes as the viewer scrolls down, and is
 * back as soon as they scroll up. What holds the bar is what scrolls.
 */
export function useAwayOnScroll(bar: RefObject<HTMLElement | null>): boolean {
  const [isAway, setIsAway] = useState(false);
  useEffect(() => {
    const element = bar.current;
    const box = element?.parentElement;
    if (!element || !box) return;
    /** Where the viewer last turned around. */
    let turned = box.scrollTop;
    let last = turned;
    const onScroll = () => {
      const top = Math.max(0, box.scrollTop);
      if (top > last !== last > turned) turned = last;
      last = top;
      if (top <= element.offsetHeight) setIsAway(false);
      else if (Math.abs(top - turned) > meantPx) setIsAway(top > turned);
    };
    box.addEventListener("scroll", onScroll, { passive: true });
    return () => box.removeEventListener("scroll", onScroll);
  }, [bar]);
  return isAway;
}
