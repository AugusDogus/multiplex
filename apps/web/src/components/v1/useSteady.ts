import { useRef } from "react";

/** `value` as it was when a menu or drawer opened, so that nothing in it moves until it closes. */
export function useSteady<A>(value: A, isOpen: boolean): A {
  const held = useRef(value);
  if (!isOpen) held.current = value;
  return held.current;
}
