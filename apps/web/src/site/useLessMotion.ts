import { useSyncExternalStore } from "react";

const lessMotion = "(prefers-reduced-motion: reduce)";

export const useLessMotion = () =>
  useSyncExternalStore(
    (changed) => {
      const query = window.matchMedia(lessMotion);
      query.addEventListener("change", changed);
      return () => query.removeEventListener("change", changed);
    },
    () => window.matchMedia(lessMotion).matches,
    () => true,
  );
