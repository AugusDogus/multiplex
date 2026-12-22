import { Command, Search } from "lucide-react";
import { Fragment, type ReactNode, useSyncExternalStore } from "react";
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
import { cn } from "~/lib/utils";

export interface AppHeaderBreadcrumb {
  readonly label: string;
  readonly href?: string | undefined;
  readonly onClick?: (() => void) | undefined;
}

export interface AppHeaderProps {
  readonly breadcrumbs?: readonly AppHeaderBreadcrumb[] | undefined;
  readonly center?: ReactNode;
  readonly mobile?: ReactNode;
  readonly trailing?: ReactNode;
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
  mobile,
  trailing,
  onSearch,
  onHome,
}: AppHeaderProps) {
  const isMac = useSyncExternalStore(subscribePlatform, isMacClient, () => false);
  const centerLayout = center !== undefined;
  const hasCustomMobile = mobile !== undefined;
  const hasBreadcrumb = (breadcrumbs?.length ?? 0) > 0;
  const showLogoOnMobile = !hasCustomMobile && !hasBreadcrumb;

  const leading = (
    <div className="flex min-w-0 flex-1 items-center gap-2">
      <SidebarTrigger className="-ml-1 hidden md:inline-flex" />

      {hasCustomMobile ? (
        <div className="flex w-full min-w-0 items-center md:hidden">{mobile}</div>
      ) : null}

      {showLogoOnMobile ? (
        <a
          href={Route.format(Route.home)}
          aria-label="Multiplex home"
          onClick={(event) => InAppLink.follow(event, onHome)}
          className="flex shrink-0 items-center gap-2 md:hidden"
        >
          <Command className="size-6" />
          <span className="text-base font-semibold tracking-tight">Multiplex</span>
        </a>
      ) : null}

      {hasBreadcrumb && breadcrumbs ? (
        <>
          <Separator orientation="vertical" className="mr-1 hidden h-4 md:block" />
          <Breadcrumb className={cn("min-w-0", hasCustomMobile ? "hidden md:block" : "flex-1")}>
            <BreadcrumbList className="scrollbar-hide flex-nowrap overflow-x-auto md:flex-wrap md:overflow-visible">
              {breadcrumbs.map((crumb, index) => (
                <Fragment key={`${crumb.label}-${index}`}>
                  {index > 0 ? <BreadcrumbSeparator /> : null}
                  <BreadcrumbItem className="max-w-[38vw] shrink-0 truncate sm:max-w-none">
                    {crumb.href && crumb.onClick ? (
                      (() => {
                        const handler = crumb.onClick;
                        return (
                          <BreadcrumbLink
                            className="block truncate"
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
                      <BreadcrumbPage className="block truncate">{crumb.label}</BreadcrumbPage>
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
      <div className="hidden md:block">
        {centerLayout ? (
          <Button
            type="button"
            variant="ghost"
            size="sm"
            onClick={onSearch}
            aria-label="Search or jump to"
            aria-keyshortcuts="Meta+K Control+K /"
            className="hidden h-8 w-8 p-0 md:inline-flex @5xl/appheader:hidden"
          >
            <Search className="size-4" />
            <span className="sr-only">Search</span>
          </Button>
        ) : null}

        <div
          className={cn(
            "relative cursor-pointer",
            centerLayout ? "hidden @5xl/appheader:block" : "block",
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
            className="h-8 w-56 cursor-pointer border-(--toolbar-border) bg-(--toolbar-control) pr-14 pl-8 lg:w-64 dark:bg-(--toolbar-control)"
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
      className={cn(
        "surface-grain frost @container/appheader sticky top-0 z-30 flex shrink-0 items-center border-b border-(--toolbar-border) bg-(--toolbar-background) text-(--toolbar-foreground)",
        centerLayout ? "min-h-16 md:h-16" : "h-16",
      )}
    >
      {centerLayout ? (
        <div className="flex w-full min-w-0 items-center gap-3 px-4 py-2 md:grid md:grid-cols-[minmax(0,1fr)_auto_minmax(0,1fr)] md:gap-x-2 md:py-0">
          <div className="flex max-w-[42vw] min-w-0 shrink-0 items-center md:col-start-1 md:w-full md:max-w-none">
            {leading}
          </div>
          <div className="flex min-w-0 flex-1 justify-start overflow-hidden md:col-start-2 md:justify-center">
            {center}
          </div>
          <div className="hidden shrink-0 items-center justify-self-end md:col-start-3 md:flex">
            {search}
          </div>
        </div>
      ) : (
        <div className="flex w-full min-w-0 items-center gap-2 px-4">
          {leading}
          <div className="ml-auto flex w-auto shrink-0 items-center gap-2">{search}</div>
        </div>
      )}
    </header>
  );
}
