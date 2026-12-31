/**
 * What pages have read from the server, kept so that going back to one draws it at once. A page
 * that opens shows what is kept, and reads it again behind that.
 */
import { type Effect, Result } from "effect";
import { useCallback, useEffect, useRef, useState, useSyncExternalStore } from "react";
import type { MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import type { DiskShelf } from "./pageDisk";
import { runResult } from "./run";
import { isUnanswered, type Lack, type Reachability } from "./serverWatch";

type Failure = { readonly message: string };
type Load<A> = () => Effect.Effect<A, Failure>;

/** What was read this recently is not asked for again, unless something has been marked since. */
export const freshMs = 30_000;

/** Counts the changes that make everything read before them out of date. */
export function makeClock() {
  let version = 0;
  const listeners = new Set<() => void>();
  return {
    version: () => version,
    tick: () => {
      version += 1;
      for (const listener of listeners) listener();
    },
    subscribe: (listener: () => void) => {
      listeners.add(listener);
      return () => void listeners.delete(listener);
    },
  };
}
type Clock = ReturnType<typeof makeClock>;

export type StoreOptions<A> = {
  /** How much to keep, in whatever `weigh` counts. The longest unused goes first. */
  readonly limit: number;
  readonly weigh: (value: A) => number;
  /** `value` with each title in it put through `change`; itself when none of them changes. */
  readonly map: (value: A, change: (item: MediaItem) => MediaItem) => A;
  /** Hears of everything that is read. */
  readonly onRead?: (value: A) => void;
  readonly clock: Clock;
  /** Hears how the reads go, and says whether the server is there. */
  readonly reach: Reachability;
  /** Where it stays over a reload. Without one it does not. */
  readonly disk?: DiskShelf<A> | undefined;
  readonly now?: () => number;
};

const same = (one: unknown, other: unknown) => JSON.stringify(one) === JSON.stringify(other);

/** `list` put through `change`; itself when nothing in it changes. */
export function mapped<A>(list: readonly A[], change: (entry: A) => A): readonly A[] {
  const next = list.map(change);
  return next.every((entry, index) => entry === list[index]) ? list : next;
}

export function keep<A>(options: StoreOptions<A>) {
  const { limit, weigh, map, clock, reach, disk, now = Date.now } = options;
  type Entry = { readonly value: A; readonly readAt: number; readonly version: number };
  /** The longest unused first. */
  const entries = new Map<string, Entry>();
  const reading = new Map<
    string,
    { readonly version: number; readonly answer: Promise<Result.Result<A, Failure>> }
  >();
  const listeners = new Map<string, Set<() => void>>();
  /** The latest change by the viewer to what is kept, and when the server has it. */
  const edits = new Map<string, { readonly saved: Promise<unknown> }>();

  /** Gone from the server, but still on screen. */
  const doomed = new Set<string>();

  /** What is kept under `key`, or was when the app was last open, which counts as old. */
  function peek(key: string): A | undefined {
    const entry = entries.get(key);
    if (entry !== undefined) return entry.value;
    const value = disk?.take(key);
    if (value !== undefined)
      entries.set(key, { value, readAt: -Infinity, version: clock.version() });
    return value;
  }
  // The disk can be slower than the first page.
  disk?.onLoaded(() => {
    for (const [key, heard] of listeners)
      if (!entries.has(key) && peek(key) !== undefined) for (const listener of heard) listener();
  });

  function put(key: string, entry: Entry) {
    if (entries.get(key)?.value === entry.value) disk?.use(key);
    else disk?.put(key, entry.value);
    entries.delete(key);
    entries.set(key, entry);
    let weight = [...entries.values()].reduce((sum, { value }) => sum + weigh(value), 0);
    for (const [old, { value }] of entries) {
      if (weight <= limit) break;
      // What is on screen stays.
      if (old === key || listeners.has(old)) continue;
      entries.delete(old);
      weight -= weigh(value);
    }
    for (const listener of listeners.get(key) ?? []) listener();
  }

  /** `next` made of the titles already there where they are the same, so only news is drawn. */
  function share(before: A | undefined, next: A): A {
    if (before === undefined) return next;
    if (same(before, next)) return before;
    const known = new Map<string, MediaItem>();
    map(before, (item) => {
      known.set(item.ratingKey, item);
      return item;
    });
    return map(next, (item) => {
      const old = known.get(item.ratingKey);
      return old !== undefined && same(old, item) ? old : item;
    });
  }

  function update(key: string, change: (value: A) => A) {
    peek(key);
    const entry = entries.get(key);
    if (entry === undefined) return;
    const value = change(entry.value);
    if (value !== entry.value) put(key, { ...entry, value });
  }

  async function ask(key: string, load: Load<A>): Promise<Result.Result<A, Failure>> {
    const edit = edits.get(key);
    if (edit !== undefined) await edit.saved;
    const version = clock.version();
    const answer = runResult(load());
    reach.follow(answer);
    const result = await answer;
    // Read before the latest change, it may not have it yet.
    if (version !== clock.version() || edit !== edits.get(key)) return ask(key, load);
    if (Result.isSuccess(result)) {
      put(key, { value: share(peek(key), result.success), readAt: now(), version });
      options.onRead?.(result.success);
    }
    return result;
  }

  return {
    peek,
    keys: () => entries.keys(),

    /** Hears when what is kept under `key` changes, and holds on to it meanwhile. */
    subscribe: (key: string, listener: () => void) => {
      const entry = entries.get(key);
      if (entry !== undefined) {
        entries.delete(key);
        entries.set(key, entry);
        disk?.use(key);
      }
      const heard = listeners.get(key) ?? new Set();
      listeners.set(key, heard.add(listener));
      return () => {
        heard.delete(listener);
        if (heard.size > 0 || listeners.get(key) !== heard) return;
        listeners.delete(key);
        if (doomed.delete(key)) entries.delete(key);
      };
    },

    /** Reads what belongs under `key`, unless that was done within `maxAgeMs` or is under way. */
    read: (
      key: string,
      load: Load<A>,
      maxAgeMs: number = freshMs,
    ): Promise<Result.Result<A, Failure>> => {
      const entry = entries.get(key);
      if (
        entry !== undefined &&
        entry.version === clock.version() &&
        now() - entry.readAt < maxAgeMs
      )
        return Promise.resolve(Result.succeed(entry.value));
      const under = reading.get(key);
      if (under?.version === clock.version()) return under.answer;
      const answer = ask(key, load).finally(() => {
        if (reading.get(key)?.answer === answer) reading.delete(key);
      });
      reading.set(key, { version: clock.version(), answer });
      return answer;
    },

    /** Keeps `value`, which came with something else, until what belongs under `key` is read. */
    offer: (key: string, value: A) => {
      if (!entries.has(key)) put(key, { value, readAt: -Infinity, version: clock.version() });
    },

    /**
     * Changes what is kept under `key`. An answer from before that is asked for again, and nothing
     * is asked until the server has the change, when `saved` is done.
     */
    change: (key: string, change: (value: A) => A, saved: Promise<unknown> = Promise.resolve()) => {
      edits.set(key, { saved });
      update(key, change);
    },

    /** Keeps `value` as what belongs under `key` now. */
    set: (key: string, value: A) => put(key, { value, readAt: now(), version: clock.version() }),

    /** What `isOld` still shows, but is read again before anything else counts as fresh. */
    outdate: (isOld: (key: string, value: A) => boolean) => {
      for (const [key, entry] of entries)
        if (isOld(key, entry.value)) entries.set(key, { ...entry, readAt: -Infinity });
    },

    /** Lets go of what is kept under the keys that `match`, but not of what is on screen. */
    forget: (match: (key: string) => boolean) => {
      const isLetGo = (key: string) => match(key) && !listeners.has(key);
      for (const key of entries.keys()) if (isLetGo(key)) entries.delete(key);
      disk?.forget(isLetGo);
    },

    /** Lets go of what is under `key`, once it is not on screen any more. */
    remove: (key: string) => {
      edits.set(key, { saved: Promise.resolve() });
      disk?.forget((other) => other === key);
      if (listeners.has(key)) doomed.add(key);
      else entries.delete(key);
    },

    /** Puts every title that is kept through `update`. */
    changeItems: (change: (item: MediaItem) => MediaItem) => {
      // A changed entry moves to the end, so the list of them is made first.
      const keys = [...entries.keys()];
      for (const key of keys) update(key, (value) => map(value, change));
    },

    /** Puts everything that is kept through `change`. */
    changeAll: (change: (value: A) => A) => {
      const keys = [...entries.keys()];
      for (const key of keys) update(key, change);
    },

    clock,
    reach,
  };
}

export type Store<A> = ReturnType<typeof keep<A>>;

export type Loaded<A> =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly problem: Problem }
  | { readonly kind: "Loaded"; readonly value: A };

const nothing = () => {};

/**
 * What a read that failed leaves to say. While the server is gone that is said once, above the page,
 * and what is missing comes by itself when it is back: until then it is `Awaited`.
 */
type Missed = { readonly kind: "Awaited" } | { readonly kind: "Failed"; readonly problem: Problem };

export type Failed = { readonly problem: Problem; readonly unanswered: boolean };

export const Failed = {
  of: (failure: Failure): Failed => ({
    problem: Problem.of(failure),
    unanswered: isUnanswered(failure),
  }),
} as const;

/** How the server stands, for a page that `lacks` something of it, if it does. */
export function useReach(reach: Reachability, lacks: Lack | undefined) {
  const standing = useSyncExternalStore(reach.subscribe, reach.standing, reach.standing);
  const lacking = standing === "Gone" ? lacks : undefined;
  useEffect(() => (lacking === undefined ? undefined : reach.lack(lacking)), [reach, lacking]);
  return {
    standing,
    /** What there is to say of a read that failed. */
    missed: (failed: Failed): Missed =>
      failed.unanswered && standing !== "Answers"
        ? { kind: "Awaited" }
        : { kind: "Failed", problem: failed.problem },
  };
}

/** What is kept under `key`, as it changes. */
export function useStored<A>(store: Store<A>, key: string | undefined): A | undefined {
  const subscribe = useCallback(
    (listener: () => void) => (key === undefined ? nothing : store.subscribe(key, listener)),
    [store, key],
  );
  const read = () => (key === undefined ? undefined : store.peek(key));
  return useSyncExternalStore(subscribe, read, read);
}

/** What is kept under each of `keys`, as it changes. */
export function useStoredAll<A>(
  store: Store<A>,
  keys: readonly string[],
): readonly (A | undefined)[] {
  const names = keys.join("\n");
  const subscribe = useCallback(
    (listener: () => void) => {
      const leave = (names === "" ? [] : names.split("\n")).map((key) =>
        store.subscribe(key, listener),
      );
      return () => {
        for (const stop of leave) stop();
      };
    },
    [store, names],
  );
  const last = useRef<readonly (A | undefined)[]>([]);
  const read = () => {
    const values = keys.map(store.peek);
    const isSame =
      values.length === last.current.length &&
      values.every((value, index) => value === last.current[index]);
    if (!isSame) last.current = values;
    return last.current;
  };
  return useSyncExternalStore(subscribe, read, read);
}

/**
 * What belongs under `key`: what is kept at once, and what the server says now as soon as it
 * does. It is read again whenever something has changed. What is on screen stays if that fails.
 * Without a `key` nothing is read. `lacks` is what the page misses until it is there.
 */
export function useKept<A>(
  store: Store<A>,
  key: string | undefined,
  load: Load<A>,
  lacks: Lack = "Part",
): {
  readonly state: Loaded<A>;
  readonly retry: () => void;
} {
  const value = useStored(store, key);
  const { clock, reach } = store;
  const version = useSyncExternalStore(clock.subscribe, clock.version, clock.version);
  const [failed, setFailed] = useState<
    Failed & { readonly key: string; readonly version: number }
  >();
  const [attempt, setAttempt] = useState(0);
  const latest = useRef(load);
  latest.current = load;

  useEffect(() => {
    if (key === undefined) return;
    let cancelled = false;
    void store
      .read(key, () => latest.current())
      .then((result) => {
        if (cancelled) return;
        setFailed(
          Result.isFailure(result) ? { ...Failed.of(result.failure), key, version } : undefined,
        );
      });
    return () => {
      cancelled = true;
    };
  }, [store, key, attempt, version]);

  const { missed } = useReach(reach, key !== undefined && value === undefined ? lacks : undefined);
  // Since something has changed it is being read again.
  const now = failed?.key === key && failed?.version === version ? failed : undefined;
  const said = now === undefined ? undefined : missed(now);
  return {
    state:
      value !== undefined
        ? { kind: "Loaded", value }
        : said?.kind === "Failed"
          ? { kind: "Failed", problem: said.problem }
          : { kind: "Loading" },
    retry: () => {
      setFailed(undefined);
      setAttempt((n) => n + 1);
    },
  };
}
