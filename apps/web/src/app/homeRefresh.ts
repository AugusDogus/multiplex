/** Keeping an open Home up to date with what is watched elsewhere, such as on a television. */
import { useEffect, useRef } from "react";

/** As often as version 1 looked. */
const lookEveryMs = 30_000;

/**
 * Calls `look` every half minute while Home `isShown` and somebody can see it, and at once when it
 * comes back into view after longer than that.
 */
export function useHomeRefresh(isShown: boolean, look: () => void, everyMs = lookEveryMs) {
  const latest = useRef(look);
  latest.current = look;
  /** Home has just been read when the app opens. */
  const lookedAt = useRef<number>(undefined);
  useEffect(() => {
    lookedAt.current ??= performance.now();
    if (!isShown) return;
    let timer: ReturnType<typeof setTimeout> | undefined;
    function wait() {
      clearTimeout(timer);
      if (document.visibilityState === "hidden") return;
      const since = performance.now() - (lookedAt.current ?? 0);
      timer = setTimeout(
        () => {
          lookedAt.current = performance.now();
          latest.current();
          wait();
        },
        Math.max(0, everyMs - since),
      );
    }
    wait();
    document.addEventListener("visibilitychange", wait);
    return () => {
      clearTimeout(timer);
      document.removeEventListener("visibilitychange", wait);
    };
  }, [isShown, everyMs]);
}
