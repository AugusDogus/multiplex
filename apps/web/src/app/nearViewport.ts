import { type RefObject, useContext, useEffect, useRef, useState } from "react";
import { type Flight, FlightContext } from "./flight";

/**
 * How far outside the visible area counts as near. Rows and pages scroll in their own containers,
 * which only `scrollMargin` reaches; browsers without it report an element once it is visible.
 */
const margins = { rootMargin: "600px", scrollMargin: "600px" };

/** Where nothing flies by. */
const always: Pick<Flight, "onceLanded"> = {
  onceLanded: (run) => {
    run();
    return undefined;
  },
};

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
  const flight = useContext(FlightContext);
  const [near, setNear] = useState(() => typeof IntersectionObserver === "undefined");
  useEffect(() => {
    const element = ref.current;
    if (near || element === null) return;
    const start = () => watch(element, () => setNear(true));
    // What flies by is not looked at, and mostly gone before anything for it could arrive.
    const cancel = (flight ?? always).onceLanded(start);
    return () => {
      cancel?.();
      unwatch(element);
    };
  }, [near, flight]);
  return [ref, near];
}
