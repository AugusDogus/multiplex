import {
  type KeyboardEvent,
  useCallback,
  useEffect,
  useLayoutEffect,
  useRef,
  useState,
} from "react";
import { flushSync } from "react-dom";
import type { MediaItem } from "../client/library";
import { LoadFailed } from "../components/ui/problem";
import { PosterPlace } from "../components/v1/MediaPosterCard";
import { cn } from "../lib/utils";
import { FlightContext, makeFlight } from "./flight";
import { gridClass } from "./gridClass";
import { type GridLayout, GridWindow, type Range } from "./gridWindow";
import { ItemTile } from "./Home";
import { GridSkelly } from "./Loading";
import { useLongList } from "./longList";
import { listPageKey, type LoadPage, pageSize, titlesIn } from "./pageCache";
import { type Mark, useScrollArea } from "./scrollPlace";
import { usePageCache } from "./warm";

export type GridShape = "poster" | "square" | "photo";

/** Up to here a list is drawn as a whole, which the browser's own search and any reader can use. */
const drawnWhole = 4 * pageSize;

/** How far down the window what the viewer looks at begins, under the header. */
const eyesPx = 120;

type View = {
  readonly near: Range;
  /** The place that has the focus, if that is not near. Its row stays, or the focus would be lost. */
  readonly held: number | undefined;
};

const sameView = (a: View | undefined, b: View) =>
  a !== undefined && a.near.from === b.near.from && a.near.to === b.near.to && a.held === b.held;

const placeOf = (target: EventTarget): number | undefined => {
  if (!(target instanceof HTMLElement)) return undefined;
  const place = target.closest<HTMLElement>("[data-place]")?.dataset["place"];
  return place === undefined ? undefined : Number(place);
};

/** The columns come from the stylesheet and a row's height from the cards, so both are measured. */
function measure(list: HTMLElement): GridLayout | undefined {
  const card = list.querySelector<HTMLElement>("[data-place]")?.getBoundingClientRect();
  if (card === undefined || card.height === 0) return undefined;
  const style = getComputedStyle(list);
  const gap = Number.parseFloat(style.rowGap) || 0;
  const columns = style.gridTemplateColumns.split(" ").filter((track) => track !== "").length;
  return { columns: Math.max(1, columns), rowHeight: card.height + gap, gap };
}

const sameLayout = (a: GridLayout | undefined, b: Pick<GridLayout, "columns" | "rowHeight">) =>
  a !== undefined && a.columns === b.columns && Math.abs(a.rowHeight - b.rowHeight) < 0.1;

/**
 * A list of any length as posters, as tall from the start as it is with all of them. Of a long one
 * only the rows near the window are drawn, and only their pages are read.
 */
export function PagedGrid(props: GridProps) {
  // Another list, as after a change of its order, has its own place and size.
  return <Grid key={props.listKey} {...props} />;
}

type GridProps = {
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
};

function Grid(props: GridProps) {
  const { listKey, shape } = props;
  const [flight] = useState(() => makeFlight());
  const [layout, setLayout] = useState<GridLayout>();
  const [view, setView] = useState<View>();
  const { state, rowAt, problem, retry } = useLongList({
    listKey,
    load: props.load,
    near: view?.near,
    flight,
  });
  const total = state.kind === "Loaded" ? state.value.totalSize : 0;
  const isWhole = total <= drawnWhole;
  const lines = state.kind === "Loaded" && total > pageSize ? state.value.lines : 0;

  const list = useRef<HTMLUListElement>(null);
  const area = useScrollArea();
  const { listPages } = usePageCache();
  /** The layout for what happens between drawings. Only a list drawn in part is drawn after it. */
  const laidOut = useRef<GridLayout>(undefined);
  const latest = useRef({ ...props, total, isWhole, view });
  latest.current = { ...props, total, isWhole, view };

  /** The title that has the focus, by its place and what it is. */
  const focused = useRef<{ readonly place: number; readonly item: string | undefined }>(undefined);
  /** The title that was pressed or focused last, which is the one to find again. */
  const chosen = useRef<number>(undefined);
  /** What was on screen, for when the columns change under it. */
  const marked = useRef<Mark>(undefined);
  /** Where this list has scrolled itself to, which is not the viewer looking at something else. */
  const ownTop = useRef<number>(undefined);

  /** How far the top of the window is past that of the list, and how tall the window is. */
  const where = useCallback(() => {
    const box = area?.element()?.getBoundingClientRect();
    const own = list.current?.getBoundingClientRect();
    return box === undefined || own === undefined
      ? undefined
      : { above: box.top - own.top, height: box.height };
  }, [area]);

  const mark = useCallback((): Mark | undefined => {
    const now = latest.current;
    const at = where();
    const { current: grid } = laidOut;
    if (grid === undefined || at === undefined || now.total === 0) return undefined;
    const { columns, rowHeight } = grid;
    const topOf = (place: number) => Math.floor(place / columns) * rowHeight - at.above;
    const isSeen = (place: number | undefined): place is number =>
      place !== undefined &&
      place < now.total &&
      topOf(place) + rowHeight > eyesPx &&
      topOf(place) < at.height;
    const kept = area?.element()?.scrollTop === ownTop.current ? marked.current?.place : undefined;
    const first = Math.max(0, Math.floor((at.above + eyesPx) / rowHeight)) * columns;
    const place = [kept, chosen.current].find(isSeen) ?? Math.min(first, now.total - 1);
    marked.current = { place, offset: topOf(place), columns, rowHeight };
    return marked.current;
  }, [area, where]);

  const topOf = useCallback(
    (to: Mark): number | undefined => {
      const now = laidOut.current;
      // What the viewer had chosen stays what to look out for.
      chosen.current ??= to.place;
      const measured = list.current === null ? undefined : (measure(list.current) ?? now);
      const at = where();
      const top = area?.element()?.scrollTop;
      if (measured === undefined || at === undefined || top === undefined) return undefined;
      if (sameLayout(measured, to)) return undefined;
      const row = Math.floor(to.place / measured.columns) * measured.rowHeight;
      return Math.max(0, top - at.above + row - to.offset);
    },
    [area, where],
  );

  /** Draws what is near the window now. */
  const look = useCallback(() => {
    const now = latest.current;
    const at = where();
    const { current: grid } = laidOut;
    // The one page of a small list is read whatever the window shows.
    if (grid === undefined || now.total <= pageSize) return;
    // Without a page that scrolls, as in a test, it is the start of the list.
    const near = GridWindow.near(at?.above ?? 0, at?.height ?? 0, now.total, grid);
    const place = focused.current?.place;
    const held =
      place === undefined || now.isWhole || (place >= near.from && place < near.to)
        ? undefined
        : place;
    const next = { near, held };
    if (sameView(now.view, next)) return;
    setView(next);
  }, [where]);

  useEffect(() => () => flight.stop(), [flight]);
  useLayoutEffect(() => area?.attach({ mark, topOf }), [area, mark, topOf]);

  const isMeasuring = !isWhole && view === undefined;
  // Again when cards leave room for more lines. A change of the width is heard of below.
  useLayoutEffect(() => {
    const drawn = list.current;
    if (drawn === null || total === 0) return;
    const measured = measure(drawn);
    if (measured === undefined) return;
    laidOut.current = measured;
    if (!isWhole) setLayout((now) => (sameLayout(now, measured) ? now : measured));
    // Back finds its place in this same frame, so there has to be that much of the page already.
    drawn.style.minHeight = isMeasuring ? `${GridWindow.height(total, measured)}px` : "";
  }, [total, lines, isWhole, isMeasuring]);
  // Once the page has been scrolled to where it was left, which happens after the effect above.
  useLayoutEffect(look, [look, layout, total, listKey]);

  useEffect(() => {
    const box = area?.element();
    if (box === undefined || box === null) return;
    const onScroll = () => {
      const now = latest.current;
      if (!now.isWhole) flight.moved(box.scrollTop, box.clientHeight);
      const at = where();
      const { current: grid } = laidOut;
      if (grid === undefined || at === undefined || now.total <= pageSize) return;
      const { columns, rowHeight } = grid;
      const { near } = now.view ?? {};
      const first = Math.max(0, Math.floor(at.above / rowHeight)) * columns;
      const last = Math.min(now.total, Math.ceil((at.above + at.height) / rowHeight) * columns);
      // Past what is drawn, it is drawn before this frame is shown.
      if (near !== undefined && (first < near.from || last > near.to)) flushSync(look);
      else look();
    };
    box.addEventListener("scroll", onScroll, { passive: true });
    const observer = new ResizeObserver(() => {
      const now = latest.current;
      const measured = list.current === null ? undefined : measure(list.current);
      if (measured === undefined) return;
      const isNew = !sameLayout(laidOut.current, measured);
      laidOut.current = measured;
      const to = marked.current;
      // The browser itself keeps the place in a list that is all there.
      if (isNew && !now.isWhole) flushSync(() => setLayout(measured));
      const top = !isNew || now.isWhole || to === undefined ? undefined : topOf(to);
      if (top !== undefined) {
        box.scrollTop = top;
        ownTop.current = box.scrollTop;
      }
      flushSync(look);
    });
    observer.observe(box);
    return () => {
      box.removeEventListener("scroll", onScroll);
      observer.disconnect();
    };
  }, [area, flight, look, topOf, where]);

  const focusOn = useCallback((place: number) => {
    const card = list.current?.querySelector<HTMLElement>(`[data-place="${place}"]`);
    card?.querySelector<HTMLElement>("a, button, [tabindex]")?.focus({ preventScroll: true });
    return card;
  }, []);

  // What had the focus was drawn anew: its title has come, or stands somewhere else now.
  useLayoutEffect(() => {
    const was = focused.current;
    const active = document.activeElement;
    if (was === undefined || (active !== null && active !== document.body)) return;
    const drawn = [...(list.current?.querySelectorAll<HTMLElement>("[data-item]") ?? [])];
    const moved = drawn.find((card) => was.item !== undefined && card.dataset["item"] === was.item);
    const place = moved === undefined ? undefined : placeOf(moved);
    focusOn(place ?? Math.min(was.place, total - 1));
  });

  const select = useCallback(
    (item: MediaItem) => {
      const now = latest.current;
      const pageAt = (index: number) => listPages.peek(listPageKey(now.listKey, index));
      const pages = now.view?.near ?? { from: 0, to: 1 };
      let first = Math.floor(pages.from / pageSize);
      while (first * pageSize < pages.to) {
        const at = pageAt(first)?.rows.findIndex(
          (row) => row.kind === "Title" && row.item.ratingKey === item.ratingKey,
        );
        if (at !== undefined && at !== -1) {
          chosen.current = first * pageSize + at;
          break;
        }
        first += 1;
      }
      area?.remember();
      // Everything that is here without a gap around it.
      const around = [...titlesIn(pageAt(first)?.rows ?? [])];
      for (let index = first - 1; ; index -= 1) {
        const page = pageAt(index);
        if (page === undefined) break;
        around.unshift(...titlesIn(page.rows));
      }
      for (let index = first + 1; ; index += 1) {
        const page = pageAt(index);
        if (page === undefined) break;
        around.push(...titlesIn(page.rows));
      }
      now.onSelect(item, around);
    },
    [area, listPages],
  );

  function onKeyDown(event: KeyboardEvent<HTMLUListElement>) {
    if (event.defaultPrevented || event.metaKey || event.ctrlKey || event.altKey || event.shiftKey)
      return;
    // In a card's menu button the arrows open the menu.
    if (event.target instanceof HTMLElement && event.target.closest("button") !== null) return;
    const from = placeOf(event.target);
    const columns = laidOut.current?.columns;
    if (from === undefined || columns === undefined) return;
    const to = GridWindow.step(from, event.key, columns, total);
    if (to === undefined) return;
    event.preventDefault();
    // Its row may not be drawn yet.
    focused.current = { place: to, item: undefined };
    flushSync(look);
    focusOn(to)?.scrollIntoView({ block: "nearest" });
  }

  if (state.kind === "Loading")
    return (
      <GridSkelly name="multiplex-library-grid" shape={shape} label={`Loading ${props.label}`} />
    );
  if (state.kind === "Failed")
    return <LoadFailed what={props.label} problem={state.problem} onRetry={retry} />;
  if (total === 0) return <p className="text-muted-foreground text-sm">{props.emptyMessage}</p>;

  const count = total > pageSize ? { "aria-setsize": total } : {};
  const card = (place: number) => {
    const row = rowAt(place);
    const item = row?.kind === "Title" ? row.item : undefined;
    const unshown = row?.kind === "Unshown" ? (row.title ?? "Unknown title") : undefined;
    // A list of one page has no places to keep, so what cannot be shown is just not there.
    if (unshown !== undefined && total <= pageSize) return null;
    const ordinal = `Title ${place + 1} of ${total}`;
    return (
      <li
        key={place}
        data-place={place}
        data-item={item?.ratingKey}
        {...count}
        {...(total > pageSize ? { "aria-posinset": place + 1 } : {})}
        className="scroll-mt-28 scroll-mb-24"
      >
        {item === undefined ? (
          <PosterPlace
            shape={shape}
            lines={lines}
            label={unshown === undefined ? ordinal : `${unshown}, cannot be shown`}
            title={unshown}
          />
        ) : (
          <ItemTile
            // Another title here is another card, with nothing left open from the last one.
            key={item.ratingKey}
            item={item}
            lines={lines}
            onSelect={select}
            onPlay={props.onPlay}
            onWatchTogether={props.onWatchTogether}
          />
        )}
      </li>
    );
  };
  const cards = ({ from, to }: Range) =>
    Array.from({ length: to - from }, (_, index) => card(from + index));

  return (
    <FlightContext.Provider value={flight}>
      <ul
        ref={list}
        // Rows keep their height in a list that is taller than what is drawn of it.
        className={cn(gridClass, "content-start", !isWhole && "[overflow-anchor:none]")}
        data-shape={shape}
        aria-label={`${props.label} items`}
        onKeyDown={onKeyDown}
        onFocus={({ target }) => {
          const place = placeOf(target);
          if (place === undefined) return;
          const item = target.closest<HTMLElement>("[data-place]")?.dataset["item"];
          focused.current = { place, item };
          chosen.current = place;
        }}
        onBlur={({ relatedTarget }) => {
          // It goes nowhere when the viewer turns to another window, and then it comes back.
          if (relatedTarget !== null || document.hasFocus()) focused.current = undefined;
        }}
      >
        {isWhole
          ? cards({ from: 0, to: total })
          : view === undefined || layout === undefined
            ? // One place to measure, in the frame that is not shown.
              cards({ from: 0, to: 1 })
            : GridWindow.parts(view.near, view.held, total, layout).flatMap((part) =>
                part.kind === "Places"
                  ? cards(part)
                  : [
                      <li
                        key={`before-${part.before}`}
                        role="none"
                        className="col-span-full"
                        style={{ height: part.height }}
                      />,
                    ],
              )}
      </ul>
      {/* At the bottom of the window while a page near it is missing, else room under the list. */}
      <div className="pointer-events-none sticky bottom-24 z-10 min-h-8 md:bottom-4">
        {problem === undefined ? null : (
          <div className="bg-popover pointer-events-auto mx-auto w-full max-w-xl rounded-xl shadow-lg">
            <LoadFailed what={`more ${props.label}`} problem={problem} onRetry={retry} />
          </div>
        )}
      </div>
    </FlightContext.Provider>
  );
}
