import { flushSync } from "react-dom";

/** Settles once the latest transition has drawn its page, which is after its address changed. */
export let pageDrawn: Promise<void> = Promise.resolve();

export function runViewTransition(update: () => void) {
  if (
    typeof document === "undefined" ||
    typeof document.startViewTransition !== "function" ||
    (typeof window !== "undefined" && window.matchMedia("(prefers-reduced-motion: reduce)").matches)
  ) {
    update();
    return;
  }
  try {
    const transition = document.startViewTransition(() => {
      flushSync(update);
    });
    pageDrawn = transition.updateCallbackDone.catch(() => undefined);
  } catch {
    update();
  }
}
