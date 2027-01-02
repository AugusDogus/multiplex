/** What the page of a server has around each of its parts, which is there before they are. */
import type { ReactNode } from "react";
import { Skeleton } from "../components/ui/skeleton";
import { PageTabs } from "../components/v1/PageTabs";
import { PlaylistSkelly } from "./pageSkeletons";
import { type Route, type ServerTab, usualDays } from "./router";
import { useServerHref } from "./serverImages";

export type ServerRoute = Extract<Route, { readonly kind: "Server" }>;

const titles = { Now: "Now Playing", History: "History", Top: "Top Played" } as const;
const tabs = ["Now", "History", "Top"] as const;

/** A part of the page as it opens, narrowed to nothing. */
const opened = (tab: ServerTab["tab"]): ServerRoute =>
  tab === "Top" ? { kind: "Server", tab, days: usualDays } : { kind: "Server", tab };

export function ServerFrame(props: {
  /** Unknown until the server has answered for the first time. */
  readonly name: string | undefined;
  readonly route: ServerRoute;
  readonly onRoute: (route: ServerRoute) => void;
  readonly children: ReactNode;
}) {
  const hrefOf = useServerHref();
  return (
    <div className="mx-auto flex w-full max-w-4xl min-w-0 flex-col gap-4 px-4 py-6 pb-24 md:px-8 lg:py-8">
      <h1 className="text-2xl font-semibold wrap-anywhere">
        {props.name ?? <Skeleton className="h-8 w-40" />}
      </h1>
      <PageTabs
        label="Server"
        className="sm:w-96"
        tabs={tabs.map((tab) => ({ id: tab, title: titles[tab], href: hrefOf(opened(tab)) }))}
        active={props.route.tab}
        onOpen={(tab) => props.onRoute(opened(tab))}
      />
      {props.children}
    </div>
  );
}

const labels = {
  Now: "Loading who is watching",
  History: "Loading what was played",
  Top: "Loading what was played most",
} as const;

export const ServerSkelly = ({ tab }: { readonly tab: ServerTab["tab"] }) => (
  <PlaylistSkelly label={labels[tab]} numbered={tab === "Top"} />
);
