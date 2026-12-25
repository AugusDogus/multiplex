import { type Effect, Result } from "effect";
import { useCallback, useEffect, useRef, useState } from "react";
import type { BrowsePage } from "../client/browse";
import type { MediaItem } from "../client/library";
import { Button } from "../components/ui/button";
import { Spinner as ButtonSpinner } from "../components/ui/spinner";
import { ItemTile } from "./Home";
import { GridSkelly } from "./Loading";
import { useProgressRevision } from "./posterActions";
import { describe, runResult } from "./run";

const pageSize = 60;
/** The page scrolls in its own container, which only `scrollMargin` reaches. */
const pageAhead = { rootMargin: "800px", scrollMargin: "800px" };

export type GridShape = "poster" | "square" | "photo";

/** Every poster grid lines up on the same columns: three on a phone, as many as fit elsewhere. */
export const gridClass =
  "grid grid-cols-3 gap-x-3 gap-y-5 max-sm:[&_.mpx-tile]:w-full sm:grid-cols-[repeat(auto-fill,minmax(160px,1fr))] sm:justify-items-center sm:gap-x-4 md:justify-items-start";

type Pages =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
  | {
      readonly kind: "Loaded";
      readonly items: readonly MediaItem[];
      /** Where the next page starts; rows Multiplex cannot show still count. */
      readonly next: number;
      readonly totalSize: number;
      readonly more: "Idle" | "Loading" | { readonly failed: string };
    };

export type LoadPage = (options: {
  readonly start: number;
  readonly size: number;
}) => Effect.Effect<BrowsePage, { readonly message: string }>;

const merged = (now: readonly MediaItem[], added: readonly MediaItem[]) => {
  const seen = new Set(now.map((item) => item.ratingKey));
  return [...now, ...added.filter((item) => !seen.has(item.ratingKey))];
};

/** A long list as posters, loading the next page as its end comes into view. */
export function PagedGrid(props: {
  /** Names the list; a new key starts it over. */
  readonly listKey: string;
  readonly load: LoadPage;
  readonly label: string;
  readonly shape: GridShape;
  readonly emptyMessage: string;
  readonly onTotal?: ((total: number) => void) | undefined;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay?: ((item: MediaItem) => void) | undefined;
  readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
}) {
  const { listKey } = props;
  const [pages, setPages] = useState<Pages>({ kind: "Loading" });
  const [attempt, setAttempt] = useState(0);
  const latest = useRef(props);
  latest.current = props;
  /** Which list an answer belongs to, so a late page never lands in another one. */
  const run = useRef(0);
  /** Rows this list has read, so rereading it keeps every page and the scroll position. */
  const read = useRef(0);
  const revision = useProgressRevision();

  useEffect(() => {
    read.current = 0;
    setPages({ kind: "Loading" });
  }, [listKey, attempt]);

  useEffect(() => {
    const id = ++run.current;
    const size = Math.max(pageSize, read.current);
    void runResult(latest.current.load({ start: 0, size })).then((result) => {
      if (id !== run.current) return;
      if (Result.isFailure(result)) {
        const message = describe(result.failure);
        return setPages((now) =>
          now.kind === "Loaded" ? { ...now, more: "Idle" } : { kind: "Failed", message },
        );
      }
      const { items, received, totalSize } = result.success;
      read.current = received;
      setPages({ kind: "Loaded", items, next: received, totalSize, more: "Idle" });
      latest.current.onTotal?.(totalSize);
    });
    return () => {
      run.current += 1;
    };
  }, [listKey, attempt, revision]);

  const loadMore = useCallback(async () => {
    if (pages.kind !== "Loaded" || pages.more === "Loading") return;
    const id = run.current;
    setPages({ ...pages, more: "Loading" });
    const result = await runResult(latest.current.load({ start: pages.next, size: pageSize }));
    if (id !== run.current) return;
    if (Result.isFailure(result))
      return setPages({ ...pages, more: { failed: describe(result.failure) } });
    const { items, received, totalSize } = result.success;
    read.current = pages.next + received;
    setPages({
      kind: "Loaded",
      items: merged(pages.items, items),
      next: pages.next + received,
      // A page with nothing in it is the end, whatever total the server claims.
      totalSize: received === 0 ? pages.next : totalSize,
      more: "Idle",
    });
  }, [pages]);

  const end = useRef<HTMLDivElement>(null);
  const waiting = pages.kind === "Loaded" && pages.more === "Idle" && pages.next < pages.totalSize;
  useEffect(() => {
    const target = end.current;
    if (!waiting || target === null) return;
    const observer = new IntersectionObserver((entries) => {
      if (entries.some((entry) => entry.isIntersecting)) void loadMore();
    }, pageAhead);
    observer.observe(target);
    return () => observer.disconnect();
  }, [waiting, loadMore]);

  if (pages.kind === "Loading")
    return (
      <GridSkelly
        name="multiplex-library-grid"
        shape={props.shape}
        label={`Loading ${props.label}`}
      />
    );
  if (pages.kind === "Failed")
    return (
      <p className="text-destructive text-sm" role="alert">
        Could not load {props.label}: {pages.message}{" "}
        <Button type="button" variant="ghost" size="sm" onClick={() => setAttempt((a) => a + 1)}>
          Retry
        </Button>
      </p>
    );
  if (pages.items.length === 0)
    return <p className="text-muted-foreground text-sm">{props.emptyMessage}</p>;

  return (
    <>
      <ul className={gridClass} data-shape={props.shape} aria-label={`${props.label} items`}>
        {pages.items.map((item) => (
          <li key={item.ratingKey}>
            <ItemTile
              item={item}
              onSelect={props.onSelect}
              onPlay={props.onPlay}
              onWatchTogether={props.onWatchTogether}
            />
          </li>
        ))}
      </ul>
      <div ref={end} className="flex min-h-8 items-center justify-center" aria-live="polite">
        {pages.more === "Loading" ? (
          <ButtonSpinner aria-label={`Loading more ${props.label}`} />
        ) : pages.more === "Idle" ? null : (
          <p className="text-destructive text-sm" role="alert">
            Could not load more {props.label}: {pages.more.failed}{" "}
            <Button type="button" variant="ghost" size="sm" onClick={() => void loadMore()}>
              Retry
            </Button>
          </p>
        )}
      </div>
    </>
  );
}
