/** What a page shows while the viewer asks it for something else. */
import { useRef } from "react";
import { type Loaded, type Store, useKept } from "./kept";

/**
 * What belongs under `key`, or what was on screen before it until that has come. `waits` says that
 * it has not.
 */
export function useKeptShown<A>(
  store: Store<A>,
  key: string,
  load: Parameters<typeof useKept<A>>[2],
): {
  readonly shown: string;
  readonly state: Loaded<A>;
  readonly waits: boolean;
  readonly retry: () => void;
} {
  const last = useRef(key);
  const before = last.current === key ? undefined : store.peek(last.current);
  const { state, retry } = useKept(store, key, load, before === undefined ? "All" : "Part");
  if (state.kind === "Loading" && before !== undefined)
    return { shown: last.current, state: { kind: "Loaded", value: before }, waits: true, retry };
  last.current = key;
  return { shown: key, state, waits: false, retry };
}
