/** Changes shown before Plex confirms them, kept to the account and server they were made under. */
import type { MediaItem } from "../client/library";
import { Ready } from "./catalogCache";

/** The account and server an optimistic change was made under. */
export type Owner = { readonly token: string; readonly machineIdentifier: string };

/** The server of the page that `ready` is for, and its account. */
export const ownerOf = (ready: Ready): Owner => ({
  token: ready.session.token,
  machineIdentifier: ready.catalog.server.machineIdentifier,
});

/**
 * Whether `ready` is still the account `owner` names, and knows its server. A late answer for
 * another Plex Home profile is dropped instead of being written over what is shown now.
 */
export const owns = (ready: Ready | undefined, owner: Owner) =>
  ready !== undefined &&
  ready.session.token === owner.token &&
  Ready.catalogOf(ready, owner.machineIdentifier) !== undefined;

/** `row` with `item` put back at `index`, unless it is already there again. */
export const reinsert = (row: readonly MediaItem[], item: MediaItem, index: number) =>
  row.some((i) => i.ratingKey === item.ratingKey)
    ? row
    : [...row.slice(0, index), item, ...row.slice(index)];
