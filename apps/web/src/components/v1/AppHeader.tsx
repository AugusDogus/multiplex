import { Command, Search } from "lucide-react";
import { Fragment, type ReactNode, useRef, useSyncExternalStore } from "react";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import {
  Breadcrumb,
  BreadcrumbItem,
  BreadcrumbLink,
  BreadcrumbList,
  BreadcrumbPage,
  BreadcrumbSeparator,
} from "~/components/ui/breadcrumb";
import { Button } from "~/components/ui/button";
import { Separator } from "~/components/ui/separator";
import { SidebarInput, SidebarTrigger } from "~/components/ui/sidebar";
import { useSidebar } from "~/components/ui/sidebar-context";
import { useAwayOnScroll } from "~/hooks/use-away-on-scroll";
import { cn } from "~/lib/utils";
import { HeaderPlaces, type Places } from "./HeaderPlaces";

export interface AppHeaderBreadcrumb {
  readonly label: string;
  /** The library that is open. It heads its page, which has no title of its own. */
  readonly isLibrary?: boolean;
  readonly href?: string | undefined;
  readonly onClick?: (() => void) | undefined;
}

export interface AppHeaderProps {
  readonly breadcrumbs?: readonly AppHeaderBreadcrumb[] | undefined;
  readonly center?: ReactNode;
  readonly trailing?: ReactNode;
  /** Where else a phone can go from here. */
  readonly places?: Places | undefined;
  readonly onSearch: () => void;
  readonly onHome: () => void;
}

function subscribePlatform(onStoreChange: () => void) {
  const timer = window.setTimeout(onStoreChange, 0);
  return () => window.clearTimeout(timer);
}

function isMacClient() {
  return typeof navigator !== "undefined" && /Mac|iPhone|iPad|iPod/.test(navigator.platform);
}

export function AppHeader({
  breadcrumbs,
  center,
  trailing,
  places,
  onSearch,
  onHome,
}: AppHeaderProps) {
  const header = useRef<HTMLElement>(null);
  const isAway = useAwayOnScroll(header);
  const isMac = useSyncExternalStore(subscribePlatform, isMacClient, () => false);
  const isCollapsed = useSidebar().state === "collapsed";
  const centerLayout = center !== undefined;
  const hasBreadcrumb = (breadcrumbs?.length ?? 0) > 0;
  const showLogoOnMobile = !hasBreadcrumb;

  const leading = (
    <div className="flex min-w-0 flex-1 items-center gap-2">
      <SidebarTrigger className="-ml-2 hidden md:inline-flex" />

      {/* On desktop the sidebar carries the brand until it is collapsed. */}
      {showLogoOnMobile || isCollapsed ? (
        <a
          href={Route.format(Route.home)}
          aria-label="Multiplex home"
          onClick={(event) => InAppLink.follow(event, onHome)}
          className={cn(
            "shrink-0 items-center gap-2",
            showLogoOnMobile ? "flex" : "hidden",
            isCollapsed ? "md:flex" : "md:hidden",
          )}
        >
          <Command className="size-6" />
          <span className="text-base font-semibold tracking-tight">Multiplex</span>
        </a>
      ) : null}

      {hasBreadcrumb && breadcrumbs ? (
        <>
          <Separator orientation="vertical" className="mr-1 hidden h-4 md:block" />
          <Breadcrumb className="min-w-0 flex-1">
            <BreadcrumbList className="scrollbar-hide flex-nowrap overflow-x-auto">
              {breadcrumbs.map((crumb, index) => (
                <Fragment key={`${crumb.label}-${index}`}>
                  {index > 0 ? <BreadcrumbSeparator /> : null}
                  <BreadcrumbItem
                    className={
                      index === breadcrumbs.length - 1
                        ? "min-w-0 flex-1 md:flex-initial"
                        : "max-w-[24vw] shrink-0 truncate sm:max-w-none"
                    }
                  >
                    {crumb.href && crumb.onClick ? (
                      (() => {
                        const handler = crumb.onClick;
                        return (
                          <BreadcrumbLink
                            className="block min-w-0 truncate"
                            render={
                              <a
                                href={crumb.href}
                                onClick={(event) => InAppLink.follow(event, handler)}
                              />
                            }
                          >
                            {crumb.label}
                          </BreadcrumbLink>
                        );
                      })()
                    ) : (
                      <BreadcrumbPage
                        title={crumb.isLibrary === true ? crumb.label : undefined}
                        className={cn(
                          "block min-w-0 truncate",
                          crumb.isLibrary === true && "md:text-base md:font-semibold",
                        )}
                      >
                        {crumb.label}
                      </BreadcrumbPage>
                    )}
                  </BreadcrumbItem>
                </Fragment>
              ))}
            </BreadcrumbList>
          </Breadcrumb>
        </>
      ) : null}
    </div>
  );

  const search = (
    <div className="flex shrink-0 items-center gap-2">
      {trailing}
      {places === undefined ? null : <HeaderPlaces {...places} />}
      <div className="hidden md:block">
        {/* Only the icon where the field would take the title's room, as with enlarged text. */}
        <Button
          type="button"
          variant="ghost"
          size="sm"
          onClick={onSearch}
          aria-label="Search or jump to"
          aria-keyshortcuts="Meta+K Control+K /"
          className={cn(
            "h-8 w-8 p-0",
            centerLayout ? "@5xl/appheader:hidden" : "@md/appheader:hidden",
          )}
        >
          <Search className="size-4" />
          <span className="sr-only">Search</span>
        </Button>

        <div
          className={cn(
            "relative hidden cursor-pointer",
            centerLayout ? "@5xl/appheader:block" : "@md/appheader:block",
          )}
        >
          <button
            type="button"
            aria-label="Search or jump to"
            aria-keyshortcuts="Meta+K Control+K /"
            className="absolute inset-0 z-10 cursor-pointer rounded-md"
            onClick={onSearch}
          />
          <SidebarInput
            placeholder="Search"
            className="h-8 w-40 cursor-pointer border-(--toolbar-border) bg-(--toolbar-control) pr-14 pl-5.5 lg:w-64 dark:bg-(--toolbar-control)"
            readOnly
            tabIndex={-1}
            aria-hidden="true"
          />
          <Search
            aria-hidden="true"
            className="text-icon-muted pointer-events-none absolute top-1/2 left-2.5 size-4 -translate-y-1/2 select-none"
          />
          <kbd className="bg-muted text-muted-foreground ring-border pointer-events-none absolute top-1/2 right-1.5 inline-flex h-5 min-w-5 -translate-y-1/2 items-center justify-center rounded-sm px-1.5 font-sans text-[11px] leading-none font-medium ring-1 select-none">
            {isMac ? "⌘ K" : "Ctrl K"}
          </kbd>
        </div>
      </div>
    </div>
  );

  return (
    <header
      ref={header}
      className={cn(
        "surface-grain frost @container/appheader sticky top-0 z-30 flex min-h-12 shrink-0 items-center border-b border-(--toolbar-border) bg-(--toolbar-background) text-(--toolbar-foreground) md:min-h-16",
        "max-md:transition-transform max-md:duration-200 max-md:focus-within:translate-y-0",
        isAway && "max-md:-translate-y-full",
      )}
    >
      {centerLayout ? (
        <div className="grid w-full min-w-0 grid-cols-[minmax(0,1fr)_auto] items-center gap-x-2 gap-y-1 px-4 py-2 md:px-8 @4xl/appheader:grid-cols-[minmax(2rem,1fr)_auto_minmax(max-content,1fr)] @4xl/appheader:py-0">
          <div className="flex w-full min-w-0 items-center">{leading}</div>
          {/* A row of its own until all of it fits beside the title and the search. On phones it
              runs to the screen edges, so the tabs scroll there. */}
          <div className="order-last col-span-2 -mx-4 flex min-w-0 overflow-hidden md:mx-0 @4xl/appheader:order-none @4xl/appheader:col-span-1 @4xl/appheader:justify-center">
            {center}
          </div>
          <div className="hidden shrink-0 items-center justify-self-end md:flex">{search}</div>
        </div>
      ) : (
        <div className="flex w-full min-w-0 items-center gap-2 px-4 md:px-8">
          {leading}
          <div className="ml-auto flex w-auto shrink-0 items-center gap-2">{search}</div>
        </div>
      )}
    </header>
  );
}
