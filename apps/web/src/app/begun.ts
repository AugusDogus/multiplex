/** Continue Watching on Home: what is in progress on every server of the account, in one row. */
import { useEffect, useMemo, useReducer, useRef } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { type PinnedSource, SidebarPins } from "../client/pinnedSources";
import { titleOn } from "./catalogCache";
import type { PageCache, PageCaches } from "./pageCache";

/** A title in the row, and where it is: the same number means another title elsewhere. */
export type Begun = { readonly server: VerifiedServer; readonly item: MediaItem };
/** What is in progress on one server. */
export type BegunOn = {
  readonly server: VerifiedServer;
  readonly items: readonly MediaItem[];
};

export const Begun = {
  key: ({ server, item }: Begun) => titleOn(server.machineIdentifier, item.ratingKey),

  /**
   * The latest watched first. Each server's titles stay in the order it gave them, because the next
   * episode of a show stands by when the last one was watched, which it does not say itself.
   */
  byTime: (servers: readonly BegunOn[]): readonly Begun[] => {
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

type Source = {
  readonly server: VerifiedServer;
  /** The libraries of it that are pinned, as version 1 asked for them. */
  readonly keys: readonly string[];
  readonly cache: PageCache;
};

/** One that is slow or does not answer is left as it was. */
const read = (client: WebClient, { server, keys, cache }: Source, maxAgeMs?: number) =>
  cache.begun.read(keys.join(","), () => client.continueWatching(server, keys), maxAgeMs);

/**
 * Home's own titles with the ones of every other server that has a pinned library. Until one has
 * answered, what was in the row of it last time stands there. Nothing in the row moves while it is
 * on screen: what is new then stands last, and takes its place when Home opens anew.
 */
export function useBegun(options: {
  readonly client: WebClient;
  /** Home's server, and everything in progress there. */
  readonly own: BegunOn;
  /** What the others had when Home was last open. */
  readonly last: readonly BegunOn[];
  readonly servers: readonly VerifiedServer[];
  readonly pinned: readonly PinnedSource[];
  readonly caches: PageCaches;
  /** Whether Home is on screen, with nothing over it. */
  readonly isShown: boolean;
  /** Hears what the others have, for the next start. */
  readonly onOthers: (others: readonly BegunOn[]) => void;
}) {
  const { client, own, last, servers, pinned, caches, isShown } = options;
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

  useEffect(() => {
    const stops = sources.flatMap((source) => {
      const { begun } = source.cache;
      const ask = () => void read(client, source);
      const stop = [begun.subscribe(source.keys.join(","), redraw), begun.clock.subscribe(ask)];
      ask();
      return stop;
    });
    return () => {
      for (const stop of stops) stop();
    };
  }, [client, sources]);

  const answers = sources.map(
    ({ server, keys, cache }): Partial<BegunOn> & Pick<BegunOn, "server"> => {
      const items = cache.begun.peek(keys.join(","));
      return items === undefined ? { server } : { server, items };
    },
  );
  const lastOf = (id: string) => last.find(({ server }) => server.machineIdentifier === id)?.items;
  const isPinned = (id: string) => pinned.some((pin) => pin.machineIdentifier === id);
  const isConnected = (id: string) => servers.some((server) => server.machineIdentifier === id);
  const others = [
    ...answers.map(({ server, items = lastOf(server.machineIdentifier) ?? [] }) => ({
      server,
      items,
    })),
    // The ones that plex.tv has not named yet.
    ...last.filter(
      ({ server: { machineIdentifier: id } }) =>
        id !== homeServer && isPinned(id) && !isConnected(id),
    ),
  ].filter(({ items }) => items.length > 0);

  const { onOthers } = options;
  const isAnswered = sources.length > 0 && answers.every(({ items }) => items !== undefined);
  const news = isAnswered ? JSON.stringify(others.map(({ items }) => items)) : undefined;
  const latest = useRef({ others, onOthers });
  latest.current = { others, onOthers };
  useEffect(() => {
    if (news !== undefined) latest.current.onOthers(latest.current.others);
  }, [news]);

  const shown = useRef<readonly string[]>([]);
  const wasShown = useRef(isShown);
  // Home opens anew: whatever came late takes its place now.
  if (isShown && !wasShown.current) shown.current = [];
  wasShown.current = isShown;
  const row = Begun.inPlace(Begun.byTime([own, ...others]), shown.current);
  shown.current = row.map(Begun.key);

  return {
    row,
    /** Asks the other servers again, however lately they were asked. */
    look: () => {
      for (const source of sources) void read(client, source, 0);
    },
  };
}
