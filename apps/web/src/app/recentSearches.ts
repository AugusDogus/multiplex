/** What was searched for last, which each profile has for itself in this browser. */
import { useState } from "react";
import { Storage } from "./storage";

const most = 5;
const same = (one: string, other: string) =>
  one.trim().toLowerCase() === other.trim().toLowerCase();

export const RecentSearches = {
  /** `words` at the front. Searched for before, they move there. */
  add: (recent: readonly string[], words: string): readonly string[] =>
    words.trim() === ""
      ? recent
      : [words.trim(), ...RecentSearches.without(recent, words)].slice(0, most),

  without: (recent: readonly string[], words: string): readonly string[] =>
    recent.filter((other) => !same(other, words)),
} as const;

/** Nothing is kept for a profile that is not known yet. */
export function useRecentSearches(profile: string | undefined) {
  const [, redraw] = useState(0);
  const list = profile === undefined ? [] : Storage.recentSearches(profile);
  function save(next: readonly string[]) {
    if (profile === undefined) return;
    Storage.saveRecentSearches(profile, next);
    redraw((n) => n + 1);
  }
  return {
    list,
    /** Called when a result is opened or Enter is pressed, not while typing. */
    add: (words: string) => save(RecentSearches.add(list, words)),
    remove: (words: string) => save(RecentSearches.without(list, words)),
    clear: () => save([]),
  };
}
export type Recent = ReturnType<typeof useRecentSearches>;
