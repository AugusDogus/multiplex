import { Command, Search } from "lucide-react";
import { Fragment, type ReactNode } from "react";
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
import { SidebarTrigger } from "~/components/ui/sidebar";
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

export function AppHeader({
  breadcrumbs,
  center,
  mobile,
  trailing,
  onSearch,
  onHome,
}: AppHeaderProps) {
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
          <Separator
            orientation="vertical"
            className={cn(
              "mr-1 hidden h-4 md:block",
              hasCustomMobile ? "hidden md:block" : "hidden md:block",
            )}
          />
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
      <Button
        type="button"
        variant="outline"
        size="sm"
        aria-label="Search or jump to"
        aria-keyshortcuts="Meta+K Control+K /"
        onClick={onSearch}
        className="text-muted-foreground hover:text-foreground hidden h-8 gap-2 rounded-lg bg-(--toolbar-control) px-2.5 text-sm font-normal md:inline-flex"
      >
        <Search className="size-3.5" />
        <span>Search</span>
        <kbd className="bg-muted text-muted-foreground rounded px-1.5 py-0.5 font-mono text-[10px]">
          ⌘K
        </kbd>
      </Button>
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
          <div className="flex min-w-0 flex-1 justify-start overflow-x-auto md:col-start-2 md:justify-center">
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
