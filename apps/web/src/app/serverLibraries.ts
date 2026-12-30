import { Result } from "effect";
import { useEffect, useMemo, useSyncExternalStore } from "react";
import type { Session } from "../client/auth";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { type LibrarySection, MediaKind } from "../client/library";
import { type PinnedSource, SidebarPins } from "../client/pinnedSources";
import type { Catalog } from "./Home";
import { runResult } from "./run";

/** What one server's `/library/sections` answered, as the More view shows it. */
export type SectionsState =
  | { readonly kind: "Loading" }
  | { readonly kind: "Loaded"; readonly sections: readonly LibrarySection[] }
  | { readonly kind: "Failed"; readonly message: string; readonly retrying: boolean };

type SectionsByServer = ReadonlyMap<string, SectionsState>;

type ListSections = (
  server: VerifiedServer,
) => Promise<Result.Result<readonly LibrarySection[], { readonly message: string }>>;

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
  create: (list: ListSections): ServerLibraries => {
    let states = empty;
    const tracked = new Map<string, VerifiedServer>();
    const listeners = new Set<() => void>();

    function set(machineIdentifier: string, state: SectionsState) {
      states = new Map(states).set(machineIdentifier, state);
      for (const listener of listeners) listener();
    }

    async function load(server: VerifiedServer) {
      const result = await list(server);
      // A newer connection to this server has its own request in flight.
      if (tracked.get(server.machineIdentifier) !== server) return;
      set(
        server.machineIdentifier,
        Result.isSuccess(result)
          ? { kind: "Loaded", sections: result.success }
          : { kind: "Failed", message: result.failure.message, retrying: false },
      );
    }

    return {
      snapshot: () => states,
      subscribe: (listener) => {
        listeners.add(listener);
        return () => listeners.delete(listener);
      },
      track: (servers) => {
        for (const server of servers) {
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

export const ServerGroups = {
  /**
   * Every server with its libraries, in discovery order. A server that was opened uses its loaded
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
      if (catalog !== undefined) {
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
) {
  // Another account sees other libraries, so its lists never mix with the last account's.
  const store = useMemo(
    () =>
      ServerLibraries.create((server) =>
        client === undefined || token === undefined
          ? Promise.resolve(Result.succeed([]))
          : runResult(client.sections(server)),
      ),
    [client, token],
  );
  useEffect(() => {
    if (servers !== undefined) store.track(servers);
  }, [store, servers]);
  const sections = useSyncExternalStore(store.subscribe, store.snapshot, store.snapshot);
  return { sections, retry: store.retry };
}
