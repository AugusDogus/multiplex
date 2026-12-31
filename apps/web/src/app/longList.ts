/** Reading a long list a page at a time, whichever of its pages are looked at. */
import { Result } from "effect";
import { useEffect, useRef, useState, useSyncExternalStore } from "react";
import type { Flight } from "./flight";
import type { Range } from "./gridWindow";
import { Failed, freshMs, type Loaded, useReach, useStored, useStoredAll } from "./kept";
import { type ListAbout, type ListPage, listPageKey, type LoadPage, pageSize } from "./pageCache";
import { usePageCache } from "./warm";

/** A page scrolled to again is not read again at once. Going back to the list as a whole does that. */
const scrolledToMs = 10 * freshMs;

/** With how much had changed when it failed. */
type FailedAt = Failed & { readonly version: number };

const pagesOf = ({ from, to }: Range): readonly number[] => {
  const first = Math.floor(from / pageSize);
  return Array.from({ length: Math.ceil(to / pageSize) - first }, (_, index) => first + index);
};

/**
 * What is known of the list `listKey`, and the pages that hold the places in `near`. Those are
 * read again whenever something has changed, and no others; while the list flies by, none is.
 */
export function useLongList(options: {
  readonly listKey: string;
  readonly load: LoadPage;
  /** Undefined until it is known what the window shows. */
  readonly near: Range | undefined;
  readonly flight: Flight;
}) {
  const { listKey, near, flight } = options;
  const { lists, listPages, readList, reach } = usePageCache();
  const about = useStored(lists, listKey);
  const isFlying = useSyncExternalStore(flight.subscribe, flight.isFlying, flight.isFlying);
  // How long the list is comes with any page of it, and a list of one page needs that whole.
  const wanted =
    about === undefined || about.totalSize <= pageSize
      ? [0]
      : near === undefined
        ? []
        : // The list may have become shorter since the window was looked at.
          pagesOf(near).filter((index) => index === 0 || index * pageSize < about.totalSize);
  const keys = wanted.map((index) => listPageKey(listKey, index));
  const held = useStoredAll(listPages, keys);

  const { clock } = listPages;
  const version = useSyncExternalStore(clock.subscribe, clock.version, clock.version);
  const [failures, setFailures] = useState<ReadonlyMap<string, FailedAt>>(new Map());
  const [attempt, setAttempt] = useState(0);
  const latest = useRef(options.load);
  latest.current = options.load;
  /** The list whose first pages on screen have been asked for. */
  const opened = useRef<string>(undefined);
  const span = wanted.join();

  useEffect(() => {
    if (isFlying || span === "") return;
    let cancelled = false;
    const maxAgeMs = opened.current === listKey ? scrolledToMs : freshMs;
    opened.current = listKey;
    for (const index of span.split(",").map(Number)) {
      const key = listPageKey(listKey, index);
      void readList(listKey, index, (page) => latest.current(page), maxAgeMs).then((result) => {
        if (cancelled) return;
        setFailures((now) => {
          if (Result.isSuccess(result) && !now.has(key)) return now;
          const next = new Map(now);
          if (Result.isSuccess(result)) next.delete(key);
          else next.set(key, { ...Failed.of(result.failure), version });
          return next;
        });
      });
    }
    return () => {
      cancelled = true;
    };
    // `claimed` changes when titles were added or removed, which outdates pages that are here.
  }, [readList, listKey, span, version, attempt, isFlying, about?.claimed]);

  const pages = new Map<number, ListPage>();
  wanted.forEach((index, at) => {
    const page = held[at];
    if (page !== undefined) pages.set(index, page);
  });
  const { standing, missed } = useReach(reach, about === undefined ? "All" : undefined);
  const said = keys.flatMap((key, index) => {
    const failed = failures.get(key);
    // Since something has changed it is being read again.
    if (failed?.version !== version) return [];
    // Far down a list nobody sees what is said above the page, so a gap there says it itself.
    const isGap = about !== undefined && held[index] === undefined && standing === "Gone";
    return isGap || missed(failed).kind === "Failed" ? [failed.problem] : [];
  });
  const [problem] = said;
  const state: Loaded<ListAbout> =
    about !== undefined
      ? { kind: "Loaded", value: about }
      : problem === undefined
        ? { kind: "Loading" }
        : { kind: "Failed", problem };
  return {
    state,
    /** The row at a place, if its page is here. */
    rowAt: (place: number) => pages.get(Math.floor(place / pageSize))?.rows[place % pageSize],
    /** Why a page that is looked at is missing or old. */
    problem,
    retry: () => {
      setFailures(new Map());
      setAttempt((n) => n + 1);
    },
  };
}
