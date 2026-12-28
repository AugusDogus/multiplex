/** The libraries the account pins in its sidebar, which Plex keeps in step everywhere. */
import { Result } from "effect";
import { useState } from "react";
import { type PinAction, type PinnedSource, SidebarPins } from "../client/pinnedSources";
import { Problem } from "../client/problem";
import type { Account } from "./account";
import type { Ready } from "./catalogCache";
import { runResult } from "./run";
import type { Notices } from "./useNotice";

export function usePins({ client, session, catalog }: Ready, account: Account, notices: Notices) {
  /** The whole pin, because section keys repeat across servers. */
  const [saving, setSaving] = useState<PinnedSource | null>(null);

  /** Pins are account-wide, so they apply whichever server is shown. */
  function show(pinned: readonly PinnedSource[]) {
    account.edits.pins += 1;
    account.changeCatalog(
      (ready) => ready.session.token === session.token,
      (now) => ({ ...now, pinned }),
    );
  }

  /**
   * Pin or unpin a library on any server in the account's synced Plex sidebar. The sidebar
   * changes at once; a failed sync puts the pins back and says so.
   */
  async function toggle(source: PinnedSource, action: PinAction) {
    if (saving !== null) return;
    const before = catalog.pinned;
    show(SidebarPins.apply(before, source, action));
    setSaving(source);
    const result = await runResult(client.togglePinnedSource(session, source, action));
    setSaving(null);
    if (Result.isSuccess(result)) {
      notices.settle("Pins");
      return show(result.success);
    }
    if (account.current()?.session.token !== session.token) return;
    show(before);
    notices.say(
      "Pins",
      Problem.of(result.failure, {
        before: `${source.title || "That library"} was not ${action === "pin" ? "pinned" : "unpinned"}.`,
      }),
    );
  }

  return { saving, toggle };
}
