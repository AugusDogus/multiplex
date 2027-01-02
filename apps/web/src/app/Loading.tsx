import { Loader2 } from "lucide-react";
import { useRef } from "react";
import { Skelly } from "use-skelly/react";
import { cn } from "../lib/utils";
import { useCellsToFill } from "./fillWindow";
import { categoryGridClass, gridClass } from "./gridClass";

/** Animated inline spinner (never bare ellipsis loading text). */
export function Spinner(props: { readonly label?: string; readonly className?: string }) {
  return (
    <span className="inline-flex items-center" role="status">
      <Loader2 className={cn("size-4 animate-spin", props.className)} aria-hidden="true" />
      {props.label ? <span className="sr-only">{props.label}</span> : null}
    </span>
  );
}

/** Shape-matched shimmer grid for library sections, collections, and playlists. */
export function GridSkelly(props: {
  readonly name: string;
  readonly shape: "poster" | "square" | "photo" | "category";
  readonly label: string;
}) {
  const grid = useRef<HTMLDivElement>(null);
  const cells = useCellsToFill(grid);
  const boxClass =
    props.shape === "square"
      ? "aspect-square"
      : props.shape === "photo"
        ? "aspect-[4/3]"
        : "aspect-[160/240]";
  return (
    // Measured once, so another number of them is another skeleton.
    <Skelly key={cells} name={props.name} loading visual="shimmer">
      <div aria-busy="true">
        <span className="sr-only" role="status">
          {props.label}
        </span>
        {props.shape === "category" ? (
          <div ref={grid} className={categoryGridClass}>
            {Array.from({ length: cells }, (_, idx) => (
              <div key={idx} className="bg-muted aspect-video rounded-lg" />
            ))}
          </div>
        ) : (
          <div ref={grid} className={gridClass}>
            {Array.from({ length: cells }, (_, idx) => (
              <div key={idx} className="flex w-full flex-col gap-2">
                <div className={cn("bg-muted rounded-md", boxClass)} />
                <div className="bg-muted h-4 w-3/4 rounded" />
                <div className="bg-muted h-3 w-1/2 rounded" />
              </div>
            ))}
          </div>
        )}
      </div>
    </Skelly>
  );
}

/** Shape-matched shimmer list for seasons, episodes, friends, and rooms. */
export function ListSkelly(props: {
  readonly name: string;
  /** How many a small panel has room for; without it, enough to fill the window. */
  readonly count?: number;
  readonly label: string;
}) {
  const list = useRef<HTMLDivElement>(null);
  const cells = useCellsToFill(list);
  return (
    // Measured once, so another number of them is another skeleton.
    <Skelly key={cells} name={props.name} loading visual="shimmer">
      <div aria-busy="true">
        <span className="sr-only" role="status">
          {props.label}
        </span>
        <div ref={list} className="flex flex-col gap-3">
          {Array.from({ length: props.count ?? cells }, (_, idx) => (
            <div
              key={idx}
              className="bg-card/60 flex items-center justify-between gap-4 rounded-xl border p-3.5"
            >
              <div className="flex flex-col gap-2">
                <div className="bg-muted h-4 w-44 rounded" />
                <div className="bg-muted h-3 w-28 rounded" />
              </div>
              <div className="bg-muted h-8 w-20 rounded-lg" />
            </div>
          ))}
        </div>
      </div>
    </Skelly>
  );
}
