import { InAppLink } from "~/app/inAppLink";
import { cn } from "~/lib/utils";

/** The parts of one page, above it. Each has an address of its own. */
export function PageTabs<Id extends string>(props: {
  readonly label: string;
  readonly tabs: readonly { readonly id: Id; readonly title: string; readonly href: string }[];
  readonly active: Id;
  readonly onOpen: (id: Id) => void;
  readonly className?: string;
}) {
  return (
    <nav
      aria-label={props.label}
      className={cn("bg-muted flex flex-wrap gap-1 rounded-lg p-1", props.className)}
    >
      {props.tabs.map(({ id, title, href }) => (
        <a
          key={id}
          href={href}
          aria-current={props.active === id ? "page" : undefined}
          onClick={(event) => InAppLink.follow(event, () => props.onOpen(id))}
          className="text-muted-foreground aria-[current=page]:bg-background aria-[current=page]:text-foreground focus-visible:ring-ring flex min-h-9 flex-1 items-center justify-center rounded-md px-2 text-sm font-medium whitespace-nowrap outline-none focus-visible:ring-2 aria-[current=page]:shadow-sm"
        >
          {title}
        </a>
      ))}
    </nav>
  );
}
