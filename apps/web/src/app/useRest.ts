/** Telling a pointer that has come to rest on something from one that passes over it. */
import { type FocusEvent, type PointerEvent, useEffect, useRef } from "react";

/** How long the pointer or the focus stays on something before that counts as interest. */
const restMs = 120;
/** How long the page has to stand still first. A busy page can stop for a moment while it scrolls. */
const stillMs = 300;

/** When anything last scrolled: what passes under a resting pointer is not what it points at. */
let scrolledAt = -stillMs;
let listensOn: Window | undefined;
function listenForScrolling() {
  if (listensOn === window) return;
  listensOn = window;
  window.addEventListener(
    "scroll",
    () => {
      scrolledAt = performance.now();
    },
    { capture: true, passive: true },
  );
}

/** Calls `onRest` once a mouse rests on the element, or the keyboard stays on it. Never on touch. */
export function useRest(onRest: (() => void) | undefined) {
  const timer = useRef<ReturnType<typeof setTimeout>>(undefined);
  const latest = useRef(onRest);
  latest.current = onRest;
  useEffect(() => () => clearTimeout(timer.current), []);
  if (onRest === undefined) return undefined;

  function wait() {
    listenForScrolling();
    clearTimeout(timer.current);
    timer.current = setTimeout(function rested() {
      const still = performance.now() - scrolledAt;
      if (still < stillMs) timer.current = setTimeout(rested, stillMs - still);
      else latest.current?.();
    }, restMs);
  }
  const leave = () => clearTimeout(timer.current);
  return {
    onPointerEnter: (event: PointerEvent) => {
      if (event.pointerType === "mouse") wait();
    },
    onPointerLeave: leave,
    onFocus: (event: FocusEvent) => {
      if (event.target.matches(":focus-visible")) wait();
    },
    onBlur: leave,
  };
}
