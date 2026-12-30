import { Effect, Result } from "effect";
import { useCallback, useEffect, useRef, useState } from "react";
import type { BrowsePage } from "../client/browse";
import type { MediaItem } from "../client/library";
import { Spinner as ButtonSpinner } from "../components/ui/spinner";
import { gridClass } from "./gridClass";
import { ItemTile } from "./Home";
import { useKept } from "./kept";
import { GridSkelly } from "./Loading";
import { Problem } from "../client/problem";
import { LoadFailed } from "../components/ui/problem";
import { runResult } from "./run";
import { usePageCache } from "./warm";

const pageSize = 60;
/** The page scrolls in its own container, which only `scrollMargin` reaches. */
const pageAhead = { rootMargin: "800px", scrollMargin: "800px" };

export type GridShape = "poster" | "square" | "photo";

/** How the page after the ones on screen is doing. */
type More = "Idle" | "Loading" | { readonly failed: Problem };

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
  /** Names the list, and what is kept of it. */
  readonly listKey: string;
  readonly load: LoadPage;
  readonly label: string;
  readonly shape: GridShape;
  readonly emptyMessage: string;
  /** Opens an item; a photo turns to the others in `list`. */
  readonly onSelect: (item: MediaItem, list: readonly MediaItem[]) => void;
  readonly onPlay?: ((item: MediaItem) => void) | undefined;
  readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
}) {
  const { listKey } = props;
  const { lists } = usePageCache();
  const latest = useRef(props);
  latest.current = props;
  const { state, retry } = useKept(
    lists,
    listKey,
    // Everything it had, so that rereading it keeps every page and the scroll position.
    () =>
      latest.current
        .load({ start: 0, size: Math.max(pageSize, lists.peek(listKey)?.next ?? 0) })
        .pipe(
          Effect.map(({ items, received, totalSize }) => ({ items, next: received, totalSize })),
        ),
  );
  const pages = state.kind === "Loaded" ? state.value : undefined;
  const [more, setMore] = useState<More>("Idle");
  useEffect(() => setMore("Idle"), [listKey]);
  /** The list on screen, so that a late page of another one is not told of here. */
  const shown = useRef(listKey);
  shown.current = listKey;

  const loadMore = useCallback(async () => {
    if (pages === undefined) return;
    setMore("Loading");
    const result = await runResult(latest.current.load({ start: pages.next, size: pageSize }));
    if (Result.isSuccess(result)) {
      const { items, received, totalSize } = result.success;
      lists.change(listKey, (now) =>
        // The list may have been read anew meanwhile; then this page is no longer the next one.
        now.next !== pages.next
          ? now
          : {
              items: merged(now.items, items),
              next: now.next + received,
              // A page with nothing in it is the end, whatever total the server claims.
              totalSize: received === 0 ? now.next : totalSize,
            },
      );
    }
    if (shown.current === listKey)
      setMore(Result.isFailure(result) ? { failed: Problem.of(result.failure) } : "Idle");
  }, [lists, listKey, pages]);

  const items = useRef<readonly MediaItem[]>([]);
  items.current = pages?.items ?? [];
  // The same function for as long as the grid is there, or every page would draw every card again.
  const select = useCallback((item: MediaItem) => latest.current.onSelect(item, items.current), []);

  const end = useRef<HTMLDivElement>(null);
  const waiting = pages !== undefined && more === "Idle" && pages.next < pages.totalSize;
  useEffect(() => {
    const target = end.current;
    if (!waiting || target === null) return;
    const observer = new IntersectionObserver((entries) => {
      if (entries.some((entry) => entry.isIntersecting)) void loadMore();
    }, pageAhead);
    observer.observe(target);
    return () => observer.disconnect();
  }, [waiting, loadMore]);

  if (state.kind === "Loading")
    return (
      <GridSkelly
        name="multiplex-library-grid"
        shape={props.shape}
        label={`Loading ${props.label}`}
      />
    );
  if (state.kind === "Failed")
    return <LoadFailed what={props.label} problem={state.problem} onRetry={retry} />;
  if (state.value.items.length === 0)
    return <p className="text-muted-foreground text-sm">{props.emptyMessage}</p>;

  return (
    <>
      <ul className={gridClass} data-shape={props.shape} aria-label={`${props.label} items`}>
        {state.value.items.map((item) => (
          <li key={item.ratingKey}>
            <ItemTile
              item={item}
              onSelect={select}
              onPlay={props.onPlay}
              onWatchTogether={props.onWatchTogether}
            />
          </li>
        ))}
      </ul>
      <div ref={end} className="flex min-h-8 items-center justify-center" aria-live="polite">
        {more === "Loading" ? (
          <ButtonSpinner aria-label={`Loading more ${props.label}`} />
        ) : more === "Idle" ? null : (
          <LoadFailed
            what={`more ${props.label}`}
            problem={more.failed}
            onRetry={() => void loadMore()}
          />
        )}
      </div>
    </>
  );
}
