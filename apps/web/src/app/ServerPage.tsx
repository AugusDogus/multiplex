/** What goes on on a server, for its owner: who watches, what was played, and what the most. */
import type { Session } from "../client/auth";
import type { WebClient } from "../client/index";
import { Account } from "../components/v1/account";
import type { Catalog } from "./Home";
import { useKept } from "./kept";
import { NowPlaying } from "./NowPlaying";
import { theServer } from "./pageCache";
import { type NameOf, namesOf } from "./playedTitle";
import { PlayHistory } from "./PlayHistory";
import { ServerFrame, type ServerRoute } from "./ServerFrame";
import { TopPlayed } from "./TopPlayed";
import { usePageCache } from "./warm";

/** What each part of the page is given. */
export type ServerPartProps = {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly user: Session["user"];
  readonly onRoute: (route: ServerRoute) => void;
  /** Opens the page of a title. */
  readonly onOpenKey: (ratingKey: string) => void;
};

export function ServerPage(props: ServerPartProps & { readonly route: ServerRoute }) {
  const { catalog, user, route, onRoute } = props;
  const { server } = catalog;
  // Until plex.tv has said whose it is, the server itself refuses whoever does not own it.
  const isForeign = server.owned !== undefined && !Account.owns(user, server);
  if (isForeign)
    return (
      <p className="text-muted-foreground mx-auto w-full max-w-4xl px-4 py-6 text-sm md:px-8 lg:py-8">
        Only the owner of {server.name} can see who watches on it.
      </p>
    );
  return (
    <ServerFrame name={server.name} route={route} onRoute={onRoute}>
      {route.tab === "Now" ? (
        <NowPlaying {...props} />
      ) : route.tab === "History" ? (
        <PlayHistory {...props} route={route} />
      ) : (
        <TopPlayed {...props} days={route.days} />
      )}
    </ServerFrame>
  );
}

/** Everybody the server knows, and what to call each of them. */
export function useViewers({ client, catalog, user }: ServerPartProps) {
  const { state } = useKept(usePageCache().viewers, theServer, () =>
    client.activity.viewers(catalog.server),
  );
  const viewers = state.kind === "Loaded" ? state.value : undefined;
  const nameOf: NameOf = namesOf(viewers ?? [], user);
  return { viewers: viewers ?? [], nameOf, isKnown: state.kind !== "Loading" };
}
