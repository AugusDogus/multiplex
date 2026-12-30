/** Continue Watching on Home: what is in progress on every server of the account, in one row. */
import { Result } from "effect";
import { useEffect, useMemo, useReducer, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { type PinnedSource, SidebarPins } from "../client/pinnedSources";
import { titleOn } from "./catalogCache";
import type { PageCache, PageCaches } from "./pageCache";

/** A title in the row, and where it is: the same number means another title elsewhere. */
export type Begun = { readonly server: VerifiedServer; readonly item: MediaItem };
type OfServer = { readonly server: VerifiedServer; readonly items: readonly MediaItem[] };

export const Begun = {
  key: ({ server, item }: Begun) => titleOn(server.machineIdentifier, item.ratingKey),

  /**
   * The latest watched first. Each server's titles stay in the order it gave them, because the next
   * episode of a show stands by when the last one was watched, which it does not say itself.
   */
  byTime: (servers: readonly OfServer[]): readonly Begun[] => {
    const timed = servers.flatMap(({ server, items }) => {
      const first = items.find((item) => item.lastViewedAt !== undefined)?.lastViewedAt ?? 0;
      let at = Math.max(first, items[0]?.lastViewedAt ?? 0);
      return items.map((item) => {
        at = Math.min(at, item.lastViewedAt ?? at);
        return { begun: { server, item }, at };
      });
    });
    // Sorting keeps the order of those with the same time.
    return timed.toSorted((a, b) => b.at - a.at).map(({ begun }) => begun);
  },

  /** `row` with what `shown` has at its place, and whatever is new after that. */
  inPlace: (row: readonly Begun[], shown: readonly string[]): readonly Begun[] => {
    const now = new Map(row.map((begun) => [Begun.key(begun), begun]));
    const known = shown.flatMap((key) => now.get(key) ?? []);
    const before = new Set(shown);
    return [...known, ...row.filter((begun) => !before.has(Begun.key(begun)))];
  },
} as const;

/** How long a row that would be empty waits for the other servers, before it gives up its place. */
const patienceMs = 3_000;

type Source = {
  readonly server: VerifiedServer;
  /** The libraries of it that are pinned, as version 1 asked for them. */
  readonly keys: readonly string[];
  readonly cache: PageCache;
};

const read = (client: WebClient, { server, keys, cache }: Source, maxAgeMs?: number) =>
  cache.begun.read(keys.join(","), () => client.continueWatching(server, keys), maxAgeMs);

/**
 * Home's own titles with the ones of every other server that has a pinned library. Each joins when
 * it has answered; one that is slow or does not answer is left out until it does.
 */
export function useBegun(options: {
  readonly client: WebClient;
  /** Home's server, and everything in progress there. */
  readonly own: OfServer;
  readonly servers: readonly VerifiedServer[];
  readonly pinned: readonly PinnedSource[];
  readonly caches: PageCaches;
  /** Whether Home is on screen, with nothing over it. */
  readonly isShown: boolean;
}) {
  const { client, own, servers, pinned, caches, isShown } = options;
  const homeServer = own.server.machineIdentifier;
  const sources = useMemo(
    () =>
      servers.flatMap((server): readonly Source[] => {
        const id = server.machineIdentifier;
        const keys = pinned.flatMap((pin) =>
          SidebarPins.isSection(pin, id, pin.directoryID) ? [pin.directoryID] : [],
        );
        return id === homeServer || keys.length === 0
          ? []
          : [{ server, keys, cache: caches.of(id) }];
      }),
    [servers, pinned, caches, homeServer],
  );
  const [, redraw] = useReducer((times: number) => times + 1, 0);
  /** The servers that did not answer when they were last asked. */
  const failed = useRef(new Set<string>());

  useEffect(() => {
    const stops = sources.flatMap((source) => {
      const { begun } = source.cache;
      const ask = () =>
        void read(client, source).then((result) => {
          const { machineIdentifier } = source.server;
          if (Result.isSuccess(result)) failed.current.delete(machineIdentifier);
          else failed.current.add(machineIdentifier);
          redraw();
        });
      const stop = [begun.subscribe(source.keys.join(","), redraw), begun.clock.subscribe(ask)];
      ask();
      return stop;
    });
    return () => {
      for (const stop of stops) stop();
    };
  }, [client, sources]);

  const answers = sources.map(({ keys, cache }) => cache.begun.peek(keys.join(",")));
  const others = sources.flatMap(({ server }, index): readonly OfServer[] => {
    const items = answers[index];
    return items === undefined || items.length === 0 ? [] : [{ server, items }];
  });

  /** Set once the viewer has a hand on the row: nothing in it moves from then on. */
  const isTouched = useRef(false);
  const shown = useRef<readonly string[]>([]);
  // Home opens anew: whatever came late takes its place now.
  const wasShown = useRef(isShown);
  if (isShown && !wasShown.current) isTouched.current = false;
  wasShown.current = isShown;

  const byTime = Begun.byTime([own, ...others]);
  // The one server of most accounts orders its row by itself, as ever.
  const row =
    isTouched.current && others.length > 0 ? Begun.inPlace(byTime, shown.current) : byTime;
  shown.current = row.map(Begun.key);

  const [isPatient, setIsPatient] = useState(true);
  useEffect(() => {
    const timer = setTimeout(() => setIsPatient(false), patienceMs);
    return () => clearTimeout(timer);
  }, []);
  const isElsewhere = pinned.some((pin) => pin.machineIdentifier !== homeServer);
  const isComing =
    isElsewhere &&
    (sources.length === 0 ||
      sources.some(
        ({ server }, index) =>
          answers[index] === undefined && !failed.current.has(server.machineIdentifier),
      ));

  return {
    row,
    /** Nothing is in the row yet, but it may be about to be: it keeps its place. */
    isComing: row.length === 0 && isPatient && isComing,
    onTouch: () => {
      isTouched.current = true;
    },
    /** Asks the other servers again, however lately they were asked. */
    look: () => {
      for (const source of sources) void read(client, source, 0);
    },
  };
}
