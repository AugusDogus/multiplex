/** The places that the bar at the bottom of a phone has no room for, one press away at the top. */
import { Bookmark } from "lucide-react";
import type { ReactNode } from "react";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import { cn } from "~/lib/utils";
import { libraryIcon } from "./libraryIcon";

export interface Places {
  /** What is on screen. */
  readonly current: Route;
  /** The server whose Live TV opens, if one of them has it. */
  readonly liveTvOn?: string | undefined;
  readonly onOpenLiveTv: (machineIdentifier: string) => void;
  readonly onOpenWatchlist: () => void;
}

const LiveTvIcon = libraryIcon("liveTv");

export const isLiveTv = (route: Route) => route.kind === "Library" && route.media === "liveTv";

export function HeaderPlaces({ current, liveTvOn, onOpenLiveTv, onOpenWatchlist }: Places) {
  const isWatchlist = current.kind === "Watchlist";
  return (
    <div className="-mr-2 flex shrink-0 items-center md:hidden">
      {liveTvOn === undefined ? null : (
        <Place
          name="Live TV"
          route={{ kind: "Library", media: "liveTv", server: liveTvOn }}
          isHere={isLiveTv(current)}
          onOpen={() => onOpenLiveTv(liveTvOn)}
        >
          <LiveTvIcon className="size-5" />
        </Place>
      )}
      <Place
        name="Watchlist"
        route={{ kind: "Watchlist" }}
        isHere={isWatchlist}
        onOpen={onOpenWatchlist}
      >
        <Bookmark className={cn("size-5", isWatchlist && "fill-current")} />
      </Place>
    </div>
  );
}

function Place(props: {
  readonly name: string;
  readonly route: Route;
  readonly isHere: boolean;
  readonly onOpen: () => void;
  readonly children: ReactNode;
}) {
  return (
    <a
      href={Route.format(props.route)}
      aria-label={props.name}
      aria-current={props.isHere ? "page" : undefined}
      onClick={(event) => InAppLink.follow(event, props.onOpen)}
      className="text-muted-foreground aria-[current=page]:text-foreground focus-visible:ring-ring flex size-11 items-center justify-center rounded-full outline-none focus-visible:ring-2"
    >
      {props.children}
    </a>
  );
}
