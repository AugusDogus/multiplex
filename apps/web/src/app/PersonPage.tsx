/** One member of a cast: their picture, their name, and what they are in on this server. */
import { Effect } from "effect";
import { useEffect } from "react";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import type { Appearances } from "../client/cast";
import { Avatar, AvatarFallback, AvatarImage } from "../components/ui/avatar";
import { LoadFailed } from "../components/ui/problem";
import { Account } from "../components/v1/account";
import { type Catalog, ItemTile } from "./Home";
import { type Loaded, useKept } from "./kept";
import { GridSkelly } from "./Loading";
import { gridClass } from "./gridClass";
import type { Route } from "./router";
import { useServerImage } from "./serverImages";
import { usePageCache } from "./warm";

export function PersonFace(props: {
  readonly name: string;
  readonly picture: string | undefined;
  readonly className: string;
}) {
  const image = useServerImage(props.picture, 320, 320);
  return (
    <Avatar className={props.className}>
      {image ? <AvatarImage src={image} alt="" /> : null}
      <AvatarFallback className="text-base">{Account.initials(props.name)}</AvatarFallback>
    </Avatar>
  );
}

const rows = (found: Appearances) =>
  [
    { title: "Movies", items: found.movies },
    { title: "TV Shows", items: found.shows },
    { title: "Episodes", items: found.episodes },
  ].filter(({ items }) => items.length > 0);

type PersonPageProps = {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly person: Extract<Route, { readonly kind: "Person" }>;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
};

export function PersonPage(props: PersonPageProps) {
  const { client, catalog, person } = props;
  const { server, libraries } = catalog;
  const { id, picture } = person;
  const { state, retry } = useKept(
    usePageCache().people,
    id,
    () => client.appearances(server, id, libraries),
    "All",
  );
  const { faces } = usePageCache();
  // For their address, which has no picture. Without one, their initials stand there.
  useEffect(() => {
    if (picture !== undefined) faces.offer(id, { picture });
  }, [faces, id, picture]);
  const [title] = state.kind === "Loaded" ? rows(state.value).flatMap(({ items }) => items) : [];
  const { state: face } = useKept(
    faces,
    picture === undefined && title !== undefined ? id : undefined,
    () =>
      (title === undefined
        ? Effect.succeed(undefined)
        : client.personPicture(server, id, title)
      ).pipe(Effect.map((theirs) => (theirs === undefined ? {} : { picture: theirs }))),
  );
  const found = face.kind === "Loaded" ? face.value.picture : undefined;

  return <PersonView {...props} picture={picture ?? found} state={state} onRetry={retry} />;
}

function PersonView(
  props: Omit<PersonPageProps, "client"> & {
    readonly picture: string | undefined;
    readonly state: Loaded<Appearances>;
    readonly onRetry: () => void;
  },
) {
  const { person, state } = props;
  return (
    <div className="flex min-w-0 flex-1 flex-col gap-8 px-4 pt-6 pb-24 md:px-8 md:pb-10">
      <header className="flex items-center gap-4 md:gap-6">
        <PersonFace
          name={person.name}
          picture={props.picture}
          className="size-24 md:size-32 [&_[data-slot=avatar-fallback]]:text-2xl"
        />
        <h1 className="min-w-0 text-2xl font-semibold tracking-tight wrap-anywhere md:text-4xl">
          {person.name}
        </h1>
      </header>
      {state.kind === "Loading" ? (
        <GridSkelly
          name="multiplex-person"
          shape="poster"
          label={`Loading what ${person.name} is in`}
        />
      ) : state.kind === "Failed" ? (
        <LoadFailed
          what={`what ${person.name} is in`}
          problem={state.problem}
          onRetry={props.onRetry}
        />
      ) : rows(state.value).length === 0 ? (
        <p className="text-muted-foreground text-sm">
          {props.catalog.server.name} has nothing with {person.name} in it.
        </p>
      ) : (
        rows(state.value).map(({ title, items }) => (
          <section key={title} className="flex flex-col gap-4">
            <h2 className="text-xl font-semibold tracking-tight sm:text-2xl">{title}</h2>
            <ul className={gridClass} aria-label={`${title} with ${person.name}`}>
              {items.map((item) => (
                <li key={item.ratingKey}>
                  <ItemTile
                    item={item}
                    onSelect={props.onSelect}
                    onPlay={props.onPlay}
                    onWatchTogether={props.onWatchTogether}
                  />
                </li>
              ))}
            </ul>
          </section>
        ))
      )}
    </div>
  );
}
