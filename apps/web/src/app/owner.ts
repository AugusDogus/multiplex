/** Changes shown before Plex confirms them, kept to the account and server they were made under. */
import type { MediaItem } from "../client/library";
import type { Ready } from "./catalogCache";
import type { Catalog } from "./Home";
import type { Screen } from "./firstScreen";

/** The account and server an optimistic change was made under. */
export type Owner = { readonly token: string; readonly machineIdentifier: string };

export const ownerOf = (ready: Ready): Owner => ({
  token: ready.session.token,
  machineIdentifier: ready.catalog.server.machineIdentifier,
});

/**
 * Whether `ready` is still the account and server `owner` names. A late answer for another Plex
 * Home profile or server is dropped instead of being written over what is shown now.
 */
export const owns = (ready: Ready | undefined, owner: Owner) =>
  ready !== undefined &&
  ready.session.token === owner.token &&
  ready.catalog.server.machineIdentifier === owner.machineIdentifier;

/** `row` with `item` put back at `index`, unless it is already there again. */
export const reinsert = (row: readonly MediaItem[], item: MediaItem, index: number) =>
  row.some((i) => i.ratingKey === item.ratingKey)
    ? row
    : [...row.slice(0, index), item, ...row.slice(index)];

/** The account on another server. Pins changed while its catalog loaded stay as they are shown. */
export const withCatalog =
  (token: string, catalog: Catalog, pinsCurrent: boolean) =>
  (now: Screen): Screen =>
    now.kind === "Ready" && now.ready.session.token === token
      ? {
          kind: "Ready",
          ready: {
            ...now.ready,
            catalog: pinsCurrent ? catalog : { ...catalog, pinned: now.ready.catalog.pinned },
          },
          freshness: "Live",
        }
      : now;
