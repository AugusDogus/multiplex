/** Everything that was played on the server, the latest first. */
import { Result } from "effect";
import { ChevronDown } from "lucide-react";
import { useEffect, useState } from "react";
import { Activity, historyPageSize, ownerId, type PlayFilter } from "../client/activity";
import { Format } from "../client/format";
import { Problem } from "../client/problem";
import {
  Menu,
  MenuCheckboxItem,
  MenuPopup,
  MenuSeparator,
  MenuSub,
  MenuSubPopup,
  MenuSubTrigger,
} from "../components/ui/menu";
import { LoadFailed } from "../components/ui/problem";
import { Mark, Trigger } from "../components/v1/LibraryControls";
import { useSteady } from "../components/v1/useSteady";
import { useMediaQuery } from "../hooks/use-media-query";
import { useStored } from "./kept";
import { useKeptShown } from "./keptShown";
import { Spinner } from "./Loading";
import { useNearViewport } from "./nearViewport";
import { type NameOf, PlayedRow, ViewerFace } from "./playedTitle";
import { ServerSkelly, type ServerRoute } from "./ServerFrame";
import { type ServerPartProps, useViewers } from "./ServerPage";
import { runResult } from "./run";
import { usePageCache } from "./warm";

type HistoryRoute = Extract<ServerRoute, { readonly tab: "History" }>;
const keyOf = ({ viewer, sectionKey }: PlayFilter) => `${viewer ?? ""}/${sectionKey ?? ""}`;
const everything = keyOf({});
/** What is played as a title of its own. */
const counted = new Set(["movies", "tv", "music"]);

export function PlayHistory(props: ServerPartProps & { readonly route: HistoryRoute }) {
  const { client, catalog, user, route, onRoute } = props;
  const { server } = catalog;
  const { plays, morePlays } = usePageCache();
  const filter: PlayFilter = { viewer: route.person, sectionKey: route.sectionKey };
  const key = keyOf(filter);
  const page = (start: number) =>
    client.activity.history(server, { ...filter, start, size: historyPageSize });
  const { shown, state, waits, retry } = useKeptShown(plays, key, () => page(0));
  const read = useStored(morePlays, shown);
  const { viewers, nameOf, isKnown } = useViewers(props);
  const [failed, setFailed] = useState<{ readonly of: string; readonly problem: Problem }>();

  // Names come with the rows, and never after them.
  if (state.kind === "Loading" || !isKnown) return <ServerSkelly tab="History" />;
  const all =
    state.kind === "Loaded" ? Activity.joined(state.value, read) : { plays: [], isLast: true };

  async function readMore() {
    setFailed(undefined);
    const asked = runResult(page(all.plays.length));
    morePlays.reach.follow(asked);
    const result = await asked;
    if (Result.isFailure(result))
      return setFailed({ of: key, problem: Problem.of(result.failure) });
    // All of it under one name, the latest included.
    const known = new Set(all.plays.map(({ id }) => id));
    const { plays: next, isLast } = result.success;
    morePlays.set(key, {
      plays: [...all.plays, ...next.filter(({ id }) => !known.has(id))],
      isLast,
    });
  }

  const before = { viewer: shown.split("/")[0], sectionKey: shown.split("/")[1] };
  const waitsFor = !waits
    ? undefined
    : before.viewer === String(filter.viewer ?? "")
      ? "Library"
      : "Person";
  const lately = new Set((plays.peek(everything)?.plays ?? []).map(({ viewer }) => viewer));

  return (
    <section className="flex flex-col gap-3" aria-label="History" aria-busy={waits || undefined}>
      <Filters
        route={route}
        nameOf={nameOf}
        viewers={viewers.map(({ id }) => id)}
        lately={lately}
        libraries={catalog.libraries
          .filter(({ kind }) => counted.has(kind))
          .map(({ section }) => section)}
        waitsFor={waitsFor}
        onRoute={onRoute}
      />
      {state.kind === "Failed" ? (
        <LoadFailed what="the history" problem={state.problem} onRetry={retry} />
      ) : all.plays.length === 0 ? (
        <p className="text-muted-foreground text-sm">
          {shown === everything ? "Nothing was played yet." : "Nothing was played here."}
        </p>
      ) : (
        <ol className="-mx-2 flex flex-col" aria-label="What was played">
          {all.plays.map(({ id, title, viewer, at }) => (
            <li
              key={id}
              className="[contain-intrinsic-block-size:auto_5.25rem] [content-visibility:auto]"
            >
              <PlayedRow title={title} onOpenKey={props.onOpenKey} className="px-2">
                <span className="text-muted-foreground flex min-w-0 items-center gap-1.5 text-xs">
                  <ViewerFace
                    viewer={{ id: viewer, name: nameOf(viewer) }}
                    user={user}
                    className="size-4"
                  />
                  <span className="truncate">{nameOf(viewer)}</span>
                  <time
                    className="-ml-0.5 shrink-0"
                    dateTime={new Date(at * 1000).toISOString()}
                    title={new Date(at * 1000).toLocaleString()}
                  >
                    · {Format.ago(at)}
                  </time>
                </span>
              </PlayedRow>
            </li>
          ))}
        </ol>
      )}
      {all.isLast || waits ? null : failed?.of === key ? (
        <LoadFailed
          what="more of the history"
          problem={failed.problem}
          onRetry={() => void readMore()}
        />
      ) : (
        <End key={`${key} ${all.plays.length}`} onNear={() => void readMore()} />
      )}
    </section>
  );
}

/** Where the rows that are here end. The next ones are asked for before anybody gets there. */
function End({ onNear }: { readonly onNear: () => void }) {
  const [end, near] = useNearViewport<HTMLDivElement>();
  useEffect(() => {
    if (near) onNear();
  }, [near]);
  return (
    <div ref={end} className="text-muted-foreground flex justify-center py-4">
      <Spinner label="Loading more" />
    </div>
  );
}

function Filters(props: {
  readonly route: HistoryRoute;
  readonly nameOf: NameOf;
  readonly viewers: readonly number[];
  /** Whoever is in the latest plays. The others are out of the way, in a list of their own. */
  readonly lately: ReadonlySet<number>;
  readonly libraries: readonly { readonly key: string; readonly title: string }[];
  /** The menu whose choice is on its way. */
  readonly waitsFor: "Person" | "Library" | undefined;
  readonly onRoute: (route: ServerRoute) => void;
}) {
  const { route, nameOf, libraries, waitsFor } = props;
  const { person, sectionKey } = route;
  const isPhone = useMediaQuery("max-md");
  const [isOpen, setOpen] = useState(false);
  const isNear = (id: number) => props.lately.has(id) || id === ownerId || id === person;
  const near = useSteady(props.viewers.filter(isNear), isOpen);
  const others = useSteady(
    props.viewers.filter((id) => !isNear(id)),
    isOpen,
  );
  const go = (to: PlayFilter) =>
    props.onRoute({
      kind: "Server",
      tab: "History",
      ...(to.viewer === undefined ? {} : { person: to.viewer }),
      ...(to.sectionKey === undefined ? {} : { sectionKey: to.sectionKey }),
    });
  const ofPerson = (id: number) => (
    <MenuCheckboxItem
      key={id}
      checked={id === person}
      closeOnClick
      onClick={() => go({ viewer: id, sectionKey })}
    >
      {nameOf(id)}
    </MenuCheckboxItem>
  );
  const who = person === undefined ? "Everyone" : nameOf(person);
  const library =
    sectionKey === undefined
      ? "All Libraries"
      : (libraries.find(({ key }) => key === sectionKey)?.title ?? "Library");
  return (
    <div
      className={`flex flex-wrap items-center gap-y-2 text-sm ${isPhone ? "gap-x-2" : "-ml-2 gap-x-1"}`}
    >
      <Menu open={isOpen} onOpenChange={setOpen}>
        <Trigger isPhone={isPhone} label={`Person: ${who}`}>
          {who}
          <Mark of={ChevronDown} isWaiting={waitsFor === "Person"} />
        </Trigger>
        <MenuPopup align="start" className="max-h-[60vh]">
          <MenuCheckboxItem
            checked={person === undefined}
            closeOnClick
            onClick={() => go({ sectionKey })}
          >
            Everyone
          </MenuCheckboxItem>
          {near.map(ofPerson)}
          {others.length === 0 ? null : (
            <>
              <MenuSeparator />
              <MenuSub>
                <MenuSubTrigger>Others</MenuSubTrigger>
                <MenuSubPopup className="max-h-[60vh]">{others.map(ofPerson)}</MenuSubPopup>
              </MenuSub>
            </>
          )}
        </MenuPopup>
      </Menu>
      {libraries.length < 2 ? null : (
        <Menu>
          <Trigger isPhone={isPhone} label={`Library: ${library}`}>
            {library}
            <Mark of={ChevronDown} isWaiting={waitsFor === "Library"} />
          </Trigger>
          <MenuPopup align="start" className="max-h-[60vh]">
            <MenuCheckboxItem
              checked={sectionKey === undefined}
              closeOnClick
              onClick={() => go({ viewer: person })}
            >
              All Libraries
            </MenuCheckboxItem>
            {libraries.map(({ key, title }) => (
              <MenuCheckboxItem
                key={key}
                checked={key === sectionKey}
                closeOnClick
                onClick={() => go({ viewer: person, sectionKey: key })}
              >
                {title}
              </MenuCheckboxItem>
            ))}
          </MenuPopup>
        </Menu>
      )}
    </div>
  );
}
