/** What was played most on the server lately, and by whom. */
import { ChevronDown } from "lucide-react";
import { useState } from "react";
import type { TopTitle } from "../client/activity";
import { Format } from "../client/format";
import { Button } from "../components/ui/button";
import { Menu, MenuCheckboxItem, MenuPopup } from "../components/ui/menu";
import { LoadFailed } from "../components/ui/problem";
import { Mark, Trigger } from "../components/v1/LibraryControls";
import { useMediaQuery } from "../hooks/use-media-query";
import { useKeptShown } from "./keptShown";
import { type NameOf, PlayedRow } from "./playedTitle";
import { type TopDays, topDays } from "./router";
import { ServerSkelly } from "./ServerFrame";
import { type ServerPartProps, useViewers } from "./ServerPage";
import { usePageCache } from "./warm";

const periods = { 7: "Last 7 Days", 30: "Last 30 Days", 365: "Last Year" } as const;
/** How many show before the rest is asked for. */
const folded = 10;
/** How many people are named. */
const named = 3;

export function TopPlayed(props: ServerPartProps & { readonly days: TopDays }) {
  const { client, catalog, days, onRoute } = props;
  const isPhone = useMediaQuery("max-md");
  const { shown, state, waits, retry } = useKeptShown(usePageCache().topPlayed, String(days), () =>
    client.activity.top(catalog.server, days),
  );
  const { nameOf, isKnown } = useViewers(props);

  if (state.kind === "Loading" || !isKnown) return <ServerSkelly tab="Top" />;
  const top = state.kind === "Loaded" ? state.value : undefined;
  const lists = [
    { name: "Movies", titles: top?.movies ?? [] },
    { name: "TV Shows", titles: top?.shows ?? [] },
  ].filter(({ titles }) => titles.length > 0);
  return (
    <section className="flex flex-col gap-4" aria-label="Top played" aria-busy={waits || undefined}>
      <div className={`flex items-center text-sm ${isPhone ? "" : "-ml-2"}`}>
        <Menu>
          <Trigger isPhone={isPhone} label={`Time: ${periods[days]}`}>
            {periods[days]}
            <Mark of={ChevronDown} isWaiting={waits} />
          </Trigger>
          <MenuPopup align="start">
            {topDays.map((choice) => (
              <MenuCheckboxItem
                key={choice}
                checked={choice === days}
                closeOnClick
                onClick={() => onRoute({ kind: "Server", tab: "Top", days: choice })}
              >
                {periods[choice]}
              </MenuCheckboxItem>
            ))}
          </MenuPopup>
        </Menu>
      </div>
      {state.kind === "Failed" ? (
        <LoadFailed what="what was played most" problem={state.problem} onRetry={retry} />
      ) : lists.length === 0 ? (
        <p className="text-muted-foreground text-sm">No movie or show was played in this time.</p>
      ) : (
        <div className="grid items-start gap-8 md:grid-cols-2">
          {lists.map(({ name, titles }) => (
            <Top
              key={`${name} ${shown}`}
              name={name}
              titles={titles}
              nameOf={nameOf}
              onOpenKey={props.onOpenKey}
            />
          ))}
        </div>
      )}
    </section>
  );
}

/** `Augie (12) · Julia (3)`, or only the name of somebody who was alone with it. */
function byWhom(by: TopTitle["by"], nameOf: NameOf) {
  const [only, ...rest] = by;
  if (only !== undefined && rest.length === 0) return nameOf(only.viewer);
  const words = by.slice(0, named).map(({ viewer, plays }) => `${nameOf(viewer)} (${plays})`);
  return [...words, ...(by.length > named ? [`${by.length - named} more`] : [])].join(" · ");
}

function Top(props: {
  readonly name: string;
  readonly titles: readonly TopTitle[];
  readonly nameOf: NameOf;
  readonly onOpenKey: (ratingKey: string) => void;
}) {
  const { name, titles, nameOf } = props;
  const [isOpen, setOpen] = useState(false);
  return (
    <section className="flex min-w-0 flex-col gap-2" aria-label={name}>
      <h2 className="text-xl font-semibold tracking-tight">{name}</h2>
      <ol className="-mx-2 flex flex-col">
        {(isOpen ? titles : titles.slice(0, folded)).map(({ title, plays, by }, index) => (
          <li key={title.ratingKey ?? title.name}>
            <PlayedRow
              title={title}
              number={index + 1}
              onOpenKey={props.onOpenKey}
              className="px-2"
            >
              <span className="text-muted-foreground text-xs tabular-nums">
                {Format.playCount(plays)}
              </span>
              <span className="text-muted-foreground line-clamp-2 text-xs tabular-nums">
                {byWhom(by, nameOf)}
              </span>
            </PlayedRow>
          </li>
        ))}
      </ol>
      {isOpen || titles.length <= folded ? null : (
        <Button type="button" variant="outline" size="sm" onClick={() => setOpen(true)}>
          Show {titles.length - folded} More
        </Button>
      )}
    </section>
  );
}
