import { Result } from "effect";
import { useEffect, useMemo, useRef, useSyncExternalStore } from "react";
import { isAwaited } from "../client/access";
import type { Session } from "../client/auth";
import type { LibraryPivots } from "../client/browse";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { type LibrarySection, MediaKind } from "../client/library";
import { type PinnedSource, SidebarPins } from "../client/pinnedSources";
import type { Catalog, ServerCatalog } from "./Home";
import { runResult } from "./run";

/** What one server's `/library/sections` answered, as the More view shows it. */
export type SectionsState =
  | { readonly kind: "Loading" }
  | {
      readonly kind: "Loaded";
      readonly sections: readonly LibrarySection[];
      /** The tabs of each, once the server has said that too. */
      readonly pivots?: LibraryPivots;
    }
  | { readonly kind: "Failed"; readonly message: string; readonly retrying: boolean };

export type SectionsByServer = ReadonlyMap<string, SectionsState>;

type ListSections = (
  server: VerifiedServer,
) => Promise<Result.Result<readonly LibrarySection[], { readonly message: string }>>;

/** Answers nothing when it does not matter or could not be read: a library then shows every tab. */
type ListPivots = (server: VerifiedServer) => Promise<LibraryPivots | undefined>;

export type ServerLibraries = {
  readonly snapshot: () => SectionsByServer;
  readonly subscribe: (listener: () => void) => () => void;
  /** List every server not listed yet, or whose verified connection changed since. */
  readonly track: (servers: readonly VerifiedServer[]) => void;
  /** List a failed server again; ignored while it is already being listed. */
  readonly retry: (machineIdentifier: string) => void;
};

const loading: SectionsState = { kind: "Loading" };
const empty: SectionsByServer = new Map();

export const ServerLibraries = {
  /** One account's per-server library lists. Each server is only asked with its own token. */
  create: (
    list: ListSections,
    listPivots: ListPivots = () => Promise.resolve(undefined),
  ): ServerLibraries => {
    let states = empty;
    const tracked = new Map<string, VerifiedServer>();
    const listeners = new Set<() => void>();

    function set(machineIdentifier: string, state: SectionsState) {
      states = new Map(states).set(machineIdentifier, state);
      for (const listener of listeners) listener();
    }

    async function load(server: VerifiedServer) {
      const asked = listPivots(server);
      const result = await list(server);
      // A newer connection to this server has its own request in flight.
      const isReplaced = () => tracked.get(server.machineIdentifier) !== server;
      if (isReplaced()) return;
      if (Result.isFailure(result)) {
        const { message } = result.failure;
        return set(server.machineIdentifier, { kind: "Failed", message, retrying: false });
      }
      const loaded = { kind: "Loaded", sections: result.success } as const;
      set(server.machineIdentifier, loaded);
      const pivots = await asked;
      if (pivots !== undefined && !isReplaced())
        set(server.machineIdentifier, { ...loaded, pivots });
    }

    return {
      snapshot: () => states,
      subscribe: (listener) => {
        listeners.add(listener);
        return () => listeners.delete(listener);
      },
      track: (servers) => {
        for (const server of servers) {
          // It is here again in a moment, with its token.
          if (isAwaited(server)) continue;
          const known = tracked.get(server.machineIdentifier);
          if (known?.uri === server.uri && known.accessToken === server.accessToken) continue;
          tracked.set(server.machineIdentifier, server);
          if (states.get(server.machineIdentifier)?.kind !== "Loaded")
            set(server.machineIdentifier, loading);
          void load(server);
        }
      },
      retry: (machineIdentifier) => {
        const server = tracked.get(machineIdentifier);
        const state = states.get(machineIdentifier);
        if (server === undefined || state?.kind !== "Failed" || state.retrying) return;
        set(machineIdentifier, { ...state, retrying: true });
        void load(server);
      },
    };
  },
} as const;

/** One library row on any server, with the exact pin Plex Web would write for it. */
export type LibraryRow = {
  readonly source: PinnedSource;
  readonly kind: MediaKind | undefined;
  readonly title: string;
  readonly serverName: string;
  readonly pinned: boolean;
  /** Whether the row's server is the one that the page on screen is on. */
  readonly active: boolean;
};

export type ServerGroup = {
  readonly server: VerifiedServer;
  readonly active: boolean;
  readonly content:
    | { readonly kind: "Loading" }
    | { readonly kind: "Loaded"; readonly rows: readonly LibraryRow[]; readonly liveTv: boolean }
    | { readonly kind: "Failed"; readonly message: string; readonly retrying: boolean };
};

type GroupInput = {
  readonly session: Session;
  readonly servers: readonly VerifiedServer[];
  /** What was opened of a server so far. */
  readonly catalogOf: (machineIdentifier: string) => Catalog | undefined;
  /** The server that the page on screen is on. */
  readonly here: string;
  readonly pinned: readonly PinnedSource[];
  readonly sections: SectionsByServer;
};

/** What a list of its libraries says of a server, for a page on it that opens before the rest. */
export const partialCatalog = (
  server: VerifiedServer,
  {
    sections,
    pivots,
  }: Pick<Extract<SectionsState, { readonly kind: "Loaded" }>, "sections" | "pivots">,
): ServerCatalog => ({
  server,
  partial: true,
  libraries: sections.map((section) => ({ ...section, items: [] })),
  channels: [],
  continueWatching: [],
  hubs: [],
  ...(pivots === undefined ? {} : { pivots }),
});

export const ServerGroups = {
  /**
   * Every server with its libraries, in discovery order. A server that was read uses its loaded
   * catalog, so it never waits on (or fails with) the background list.
   */
  of: (input: GroupInput): readonly ServerGroup[] =>
    input.servers.map((server): ServerGroup => {
      const { session, pinned, sections } = input;
      const active = server.machineIdentifier === input.here;
      const catalog = input.catalogOf(server.machineIdentifier);
      const rowsOf = (listed: readonly LibrarySection[]) =>
        listed.map(({ kind, section }): LibraryRow => {
          const source = SidebarPins.forSection(
            server,
            section,
            server.accessToken === session.token,
          );
          return {
            source,
            kind,
            title: section.title || MediaKind.label(kind),
            serverName: server.name,
            pinned: pinned.some((pin) => SidebarPins.same(pin, source)),
            active,
          };
        });
      if (catalog !== undefined && catalog.partial !== true) {
        const shown = catalog.libraries.filter((library) => library.items.length > 0);
        return {
          server,
          active,
          content: {
            kind: "Loaded",
            rows: rowsOf(shown),
            liveTv: catalog.channels.length > 0 && !shown.some((l) => l.kind === "liveTv"),
          },
        };
      }
      const state = sections.get(server.machineIdentifier) ?? loading;
      return {
        server,
        active,
        content:
          state.kind === "Loaded"
            ? { kind: "Loaded", rows: rowsOf(state.sections), liveTv: false }
            : state,
      };
    }),

  /** Whether a server lists this library, as far as is known. */
  has: (
    groups: readonly ServerGroup[],
    library: { readonly server: string; readonly sectionKey: string },
  ) => {
    const content = groups.find((g) => g.server.machineIdentifier === library.server)?.content;
    return (
      content?.kind === "Loaded" &&
      content.rows.some(({ source }) => source.directoryID === library.sectionKey)
    );
  },

  /**
   * The account's pins across every known server, in Plex order. A pin whose server has not
   * listed its libraries (yet) keeps the title Plex saved; one its server no longer has is dropped.
   */
  pins: (groups: readonly ServerGroup[], pinned: readonly PinnedSource[]): readonly LibraryRow[] =>
    pinned.flatMap((pin): readonly LibraryRow[] => {
      const group = groups.find((g) => g.server.machineIdentifier === pin.machineIdentifier);
      if (group === undefined) return [];
      if (group.content.kind === "Loaded") {
        const row = group.content.rows.find((r) => SidebarPins.same(r.source, pin));
        return row === undefined ? [] : [{ ...row, source: pin }];
      }
      return [
        {
          source: pin,
          kind: SidebarPins.mediaKind(pin),
          title: pin.title ?? `Library ${pin.directoryID}`,
          serverName: group.server.name,
          pinned: true,
          active: group.active,
        },
      ];
    }),
} as const;

/** Lists every server's libraries in the background for the signed-in account. */
export function useServerLibraries(
  client: WebClient | undefined,
  token: string | undefined,
  servers: readonly VerifiedServer[] | undefined,
  /** Its tabs came with everything else about it. */
  homeServer: string,
) {
  const home = useRef(homeServer);
  home.current = homeServer;
  // Another account sees other libraries, so its lists never mix with the last account's.
  const store = useMemo(
    () =>
      ServerLibraries.create(
        (server) =>
          client === undefined || token === undefined
            ? Promise.resolve(Result.succeed([]))
            : runResult(client.sections(server)),
        async (server) => {
          if (client === undefined || server.machineIdentifier === home.current) return undefined;
          return Result.getOrUndefined(await runResult(client.libraryPivots(server)));
        },
      ),
    [client, token],
  );
  useEffect(() => {
    if (servers !== undefined) store.track(servers);
  }, [store, servers]);
  const sections = useSyncExternalStore(store.subscribe, store.snapshot, store.snapshot);
  return { sections, retry: store.retry };
}
