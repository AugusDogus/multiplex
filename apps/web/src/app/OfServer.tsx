/** A part of a page that belongs to another server than the rest of it, such as a card on Home. */
import { type ReactNode, useMemo } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { CardActions } from "./pageActions";
import type { PageCaches } from "./pageCache";
import { type PosterActionsContextValue, PosterActionsProvider } from "./posterActions";
import { ServerImages } from "./serverImages";
import { Browsing } from "./warm";

/** What cards need to act on the server they are of. */
export type Servers = {
  readonly client: WebClient;
  readonly caches: PageCaches;
  readonly cardsOf: (server: VerifiedServer) => CardActions;
  readonly isOnWatchlist: PosterActionsContextValue["isOnWatchlist"];
  /** Whether an item of a server can join the music that plays. */
  readonly canQueueOn: (machineIdentifier: string) => PosterActionsContextValue["canQueue"];
};

/** Everything below loads from `server`, links to it, remembers for it and acts on it. */
export function OfServer(props: {
  readonly server: VerifiedServer;
  readonly of: Servers;
  readonly children: ReactNode;
}) {
  const { server } = props;
  const { client, caches, cardsOf, isOnWatchlist, canQueueOn } = props.of;
  const id = server.machineIdentifier;
  const actions = useMemo(
    () => ({ ...cardsOf(server), isOnWatchlist, canQueue: canQueueOn(id) }),
    [cardsOf, server, isOnWatchlist, canQueueOn, id],
  );
  return (
    <ServerImages client={client} server={server}>
      <Browsing client={client} server={server} cache={caches.of(id)}>
        <PosterActionsProvider value={actions}>{props.children}</PosterActionsProvider>
      </Browsing>
    </ServerImages>
  );
}
