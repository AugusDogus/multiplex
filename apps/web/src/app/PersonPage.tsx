/** One member of a cast: their picture, their name, and what they are in on this server. */
import { Result } from "effect";
import { useEffect, useState } from "react";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import type { Appearances } from "../client/cast";
import { Problem } from "../client/problem";
import { Avatar, AvatarFallback, AvatarImage } from "../components/ui/avatar";
import { LoadFailed } from "../components/ui/problem";
import { Account } from "../components/v1/account";
import { type Catalog, ItemTile } from "./Home";
import { GridSkelly } from "./Loading";
import { gridClass } from "./gridClass";
import { useProgressRevision } from "./posterActions";
import type { Route } from "./router";
import { runResult } from "./run";
import { useServerImage } from "./serverImages";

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

type Loaded =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly problem: Problem }
  | { readonly kind: "Loaded"; readonly in: Appearances };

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
  const [state, setState] = useState<Loaded>({ kind: "Loading" });
  const [attempt, setAttempt] = useState(0);
  const [found, setFound] = useState<string>();
  const revision = useProgressRevision();
  const { id, picture } = person;

  useEffect(() => {
    let cancelled = false;
    void runResult(client.appearances(server, id, libraries)).then(async (result) => {
      if (cancelled) return;
      setState((now) =>
        Result.isSuccess(result)
          ? { kind: "Loaded", in: result.success }
          : // What is on screen is still right.
            now.kind === "Loaded"
            ? now
            : { kind: "Failed", problem: Problem.of(result.failure) },
      );
      if (picture !== undefined || Result.isFailure(result)) return;
      // Opened by its address, which has no picture. Without one, their initials stand there.
      const { movies, shows, episodes } = result.success;
      const [title] = [...movies, ...shows, ...episodes];
      if (title === undefined) return;
      const theirs = await runResult(client.personPicture(server, id, title));
      if (!cancelled && Result.isSuccess(theirs)) setFound(theirs.success);
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, libraries, id, picture, attempt, revision]);

  return (
    <PersonView
      {...props}
      picture={picture ?? found}
      state={state}
      onRetry={() => {
        setState({ kind: "Loading" });
        setAttempt((n) => n + 1);
      }}
    />
  );
}

function PersonView(
  props: Omit<PersonPageProps, "client"> & {
    readonly picture: string | undefined;
    readonly state: Loaded;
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
      ) : rows(state.in).length === 0 ? (
        <p className="text-muted-foreground text-sm">
          {props.catalog.server.name} has nothing with {person.name} in it.
        </p>
      ) : (
        rows(state.in).map(({ title, items }) => (
          <section key={title} className="flex flex-col gap-4">
            <h2 className="text-2xl font-semibold tracking-tight">{title}</h2>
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
