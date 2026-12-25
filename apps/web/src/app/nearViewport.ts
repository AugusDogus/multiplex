import { type RefObject, useEffect, useRef, useState } from "react";

/**
 * How far outside the visible area counts as near. Rows and pages scroll in their own containers,
 * which only `scrollMargin` reaches; browsers without it report an element once it is visible.
 */
const margins = { rootMargin: "600px", scrollMargin: "600px" };

const watched = new Map<Element, () => void>();
let observer: IntersectionObserver | undefined;

/** Calls `onNear` once, when `element` first comes near the viewport. */
function watch(element: Element, onNear: () => void) {
  observer ??= new IntersectionObserver((entries) => {
    for (const { isIntersecting, target } of entries) {
      if (!isIntersecting) continue;
      const notify = watched.get(target);
      unwatch(target);
      notify?.();
    }
  }, margins);
  watched.set(element, onNear);
  observer.observe(element);
}

function unwatch(element: Element) {
  watched.delete(element);
  observer?.unobserve(element);
}

/**
 * Whether the element holding `ref` has been near the viewport yet, so long pages only pay for
 * what the viewer can reach. It never turns back off. Always near without IntersectionObserver.
 */
export function useNearViewport<E extends Element>(): readonly [RefObject<E | null>, boolean] {
  const ref = useRef<E>(null);
  const [near, setNear] = useState(() => typeof IntersectionObserver === "undefined");
  useEffect(() => {
    const element = ref.current;
    if (near || element === null) return;
    watch(element, () => setNear(true));
    return () => unwatch(element);
  }, [near]);
  return [ref, near];
}
