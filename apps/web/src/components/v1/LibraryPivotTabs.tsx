import { Layers, LibraryBig, ListVideo, Sparkles, type LucideIcon } from "lucide-react";
import { cn } from "~/lib/utils";

export type LibraryPivotId = "recommended" | "library" | "collections" | "playlists";

interface PivotOption {
  readonly id: LibraryPivotId;
  readonly label: string;
  readonly icon: LucideIcon;
}

const PIVOTS: readonly PivotOption[] = [
  { id: "recommended", label: "Recommended", icon: Sparkles },
  { id: "library", label: "Library", icon: LibraryBig },
  { id: "collections", label: "Collections", icon: Layers },
  { id: "playlists", label: "Playlists", icon: ListVideo },
];

export interface LibraryPivotTabsProps {
  readonly active: LibraryPivotId;
  readonly onSelect: (pivot: LibraryPivotId) => void;
  readonly className?: string;
}

export function LibraryPivotTabs({ active, onSelect, className }: LibraryPivotTabsProps) {
  return (
    <nav
      aria-label="Library views"
      className={cn(
        "scrollbar-hide md:bg-muted relative flex w-full max-w-full min-w-0 items-center justify-start gap-1.5 overflow-x-auto bg-transparent py-0.5 md:w-fit md:gap-1 md:rounded-full md:p-1",
        className,
      )}
    >
      {PIVOTS.map((pivot) => {
        const Icon = pivot.icon;
        const isActive = active === pivot.id;
        return (
          <button
            key={pivot.id}
            type="button"
            aria-pressed={isActive}
            onClick={() => onSelect(pivot.id)}
            className={cn(
              "focus-visible:ring-ring relative z-10 flex shrink-0 cursor-pointer items-center rounded-lg border px-3 py-1.5 text-sm font-medium whitespace-nowrap transition-colors duration-150 ease-out focus-visible:ring-2 focus-visible:outline-none md:rounded-full md:border-0 @5xl/appheader:gap-2 @5xl/appheader:px-4",
              isActive
                ? "border-border/60 bg-muted text-foreground md:bg-background shadow-sm"
                : "text-muted-foreground hover:bg-muted/50 hover:text-foreground border-transparent md:hover:bg-transparent",
            )}
          >
            <Icon
              aria-hidden="true"
              className={cn(
                "hidden size-4 shrink-0 @5xl/appheader:block",
                isActive ? "text-foreground" : "text-muted-foreground",
              )}
            />
            <span>{pivot.label}</span>
          </button>
        );
      })}
    </nav>
  );
}
