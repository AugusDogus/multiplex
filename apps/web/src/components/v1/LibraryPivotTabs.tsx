import { Layers, LayoutGrid, LibraryBig, ListVideo, Sparkles, type LucideIcon } from "lucide-react";
import {
  type CSSProperties,
  type TransitionEvent,
  useEffect,
  useLayoutEffect,
  useRef,
  useState,
} from "react";
import { flushSync } from "react-dom";
import { InAppLink } from "~/app/inAppLink";
import type { Route } from "~/app/router";
import { useServerHref } from "~/app/serverImages";
import type { LibraryPivot } from "~/client/browse";
import { cn } from "~/lib/utils";

interface PivotOption {
  readonly id: LibraryPivot;
  readonly label: string;
  readonly icon: LucideIcon;
}

const PIVOTS: readonly PivotOption[] = [
  { id: "recommended", label: "Recommended", icon: Sparkles },
  { id: "library", label: "Library", icon: LibraryBig },
  { id: "collections", label: "Collections", icon: Layers },
  { id: "playlists", label: "Playlists", icon: ListVideo },
  { id: "categories", label: "Categories", icon: LayoutGrid },
];

interface PillMetrics {
  readonly width: number;
  readonly height: number;
  readonly x: number;
  readonly y: number;
  readonly ready: boolean;
}

const EMPTY_PILL: PillMetrics = { width: 0, height: 0, x: 0, y: 0, ready: false };

function readTabMetrics(tab: HTMLElement): PillMetrics {
  return {
    width: tab.offsetWidth,
    height: tab.offsetHeight,
    x: tab.offsetLeft,
    y: tab.offsetTop,
    ready: true,
  };
}

function readPillVisualMetrics(pill: HTMLElement): PillMetrics | null {
  const style = window.getComputedStyle(pill);
  const width = Number.parseFloat(style.width);
  const height = Number.parseFloat(style.height);
  if (!Number.isFinite(width) || !Number.isFinite(height) || width <= 0 || height <= 0) {
    return null;
  }
  const transform = style.transform;
  let x = 0;
  let y = 0;
  if (transform && transform !== "none") {
    const matrix = new DOMMatrixReadOnly(transform);
    x = matrix.m41;
    y = matrix.m42;
  }
  return { width, height, x, y, ready: true };
}

function pillStyle(pill: PillMetrics): CSSProperties {
  return {
    width: `${pill.width}px`,
    height: `${pill.height}px`,
    transform: `translate3d(${pill.x}px, ${pill.y}px, 0)`,
  };
}

export interface LibraryPivotTabsProps {
  /** The tabs this library has. */
  readonly pivots: readonly LibraryPivot[];
  readonly active: LibraryPivot;
  readonly routeOf: (pivot: LibraryPivot) => LibraryRoute;
  readonly onSelect: (route: LibraryRoute) => void;
  /** Words over a line, as under a library's name on a phone. */
  readonly look?: "Line";
}
type LibraryRoute = Extract<Route, { readonly kind: "Section" }>;

export function LibraryPivotTabs({
  pivots,
  active,
  routeOf,
  onSelect,
  look,
}: LibraryPivotTabsProps) {
  const isLine = look === "Line";
  const hrefOf = useServerHref();
  const scrollRef = useRef<HTMLElement>(null);
  const pillRef = useRef<HTMLSpanElement>(null);
  const tabRefs = useRef(new Map<LibraryPivot, HTMLAnchorElement>());
  const hasMeasuredRef = useRef(false);
  const slidingRef = useRef(false);
  const moveRafRef = useRef(0);
  const enableMotionRafRef = useRef(0);

  const [pill, setPill] = useState<PillMetrics>(EMPTY_PILL);
  const [motionEnabled, setMotionEnabled] = useState(false);

  const movePillToTab = (pivotId: LibraryPivot, options?: { readonly snap?: boolean }) => {
    const targetTab = tabRefs.current.get(pivotId);
    if (!targetTab) return;

    cancelAnimationFrame(moveRafRef.current);
    const target = readTabMetrics(targetTab);
    const pillElement = pillRef.current;
    const visual =
      pillElement && hasMeasuredRef.current ? readPillVisualMetrics(pillElement) : null;

    if (options?.snap || !visual || !pillElement) {
      hasMeasuredRef.current = true;
      slidingRef.current = false;
      if (pillElement) pillElement.style.transition = "none";
      flushSync(() => {
        setPill(target);
      });
      if (pillElement) {
        void pillElement.offsetWidth;
        pillElement.style.transition = "";
      }
      cancelAnimationFrame(enableMotionRafRef.current);
      enableMotionRafRef.current = requestAnimationFrame(() => {
        setMotionEnabled(true);
      });
      return;
    }

    const previousTransition = pillElement.style.transition;
    pillElement.style.transition = "none";
    pillElement.style.width = `${visual.width}px`;
    pillElement.style.height = `${visual.height}px`;
    pillElement.style.transform = `translate3d(${visual.x}px, ${visual.y}px, 0)`;
    void pillElement.offsetWidth;
    pillElement.style.transition = previousTransition;

    flushSync(() => {
      setPill(visual);
    });

    const prefersReducedMotion = window.matchMedia("(prefers-reduced-motion: reduce)").matches;
    const willAnimate = motionEnabled && !prefersReducedMotion;
    slidingRef.current = willAnimate;
    hasMeasuredRef.current = true;
    setMotionEnabled(true);

    moveRafRef.current = requestAnimationFrame(() => {
      setPill(target);
      if (!willAnimate) slidingRef.current = false;
    });
  };

  useLayoutEffect(() => {
    const nav = scrollRef.current;
    const activeTab = tabRefs.current.get(active);
    if (!nav || !activeTab) return;

    if (!hasMeasuredRef.current) {
      movePillToTab(active, { snap: true });
    } else {
      movePillToTab(active);
    }

    // Tabs that do not all fit scroll, so the open one must not be the one cut off.
    nav.scrollTo({ left: activeTab.offsetLeft - (nav.clientWidth - activeTab.offsetWidth) / 2 });

    const onResize = () => {
      if (slidingRef.current) return;
      const tab = tabRefs.current.get(active);
      if (tab) setPill(readTabMetrics(tab));
    };

    const observer = new ResizeObserver(onResize);
    observer.observe(nav);
    observer.observe(activeTab);
    window.addEventListener("resize", onResize);
    return () => {
      observer.disconnect();
      window.removeEventListener("resize", onResize);
    };
  }, [active]);

  useEffect(() => {
    return () => {
      cancelAnimationFrame(moveRafRef.current);
      cancelAnimationFrame(enableMotionRafRef.current);
    };
  }, []);

  const onPillTransitionEnd = (event: TransitionEvent<HTMLSpanElement>) => {
    if (event.propertyName !== "transform") return;
    slidingRef.current = false;
  };

  return (
    <nav
      ref={scrollRef}
      aria-label="Library views"
      className={
        isLine
          ? "scrollbar-hide relative flex min-w-0 overflow-x-auto px-1.5"
          : "scrollbar-hide md:bg-muted relative flex w-full max-w-full min-w-0 items-center justify-start gap-1 overflow-x-auto bg-transparent px-4 py-0.5 md:gap-0 max-md:mask-r-from-[calc(100%-1rem)] md:w-fit md:rounded-full md:p-1"
      }
    >
      <span
        ref={pillRef}
        aria-hidden="true"
        onTransitionEnd={onPillTransitionEnd}
        className={cn(
          "pointer-events-none absolute top-0 left-0 z-0",
          isLine
            ? "after:bg-foreground after:absolute after:inset-x-2.5 after:bottom-0 after:h-0.75 after:rounded-full"
            : "border-border/60 bg-muted md:bg-background rounded-lg border shadow-sm md:rounded-full md:border-0 md:shadow-sm",
          motionEnabled &&
            "transition-[transform,width,height] duration-[280ms] ease-in-out motion-reduce:transition-none",
          pill.ready ? "opacity-100" : "opacity-0",
        )}
        style={pillStyle(pill)}
      />
      {PIVOTS.filter((pivot) => pivots.includes(pivot.id)).map((pivot) => {
        const Icon = pivot.icon;
        const isActive = active === pivot.id;
        const route = routeOf(pivot.id);
        return (
          <a
            key={pivot.id}
            ref={(node) => {
              if (node) tabRefs.current.set(pivot.id, node);
              else tabRefs.current.delete(pivot.id);
            }}
            href={hrefOf(route)}
            aria-current={isActive ? "page" : undefined}
            // It would drag the link along instead of scrolling the row.
            draggable={false}
            onClick={(event) => InAppLink.follow(event, () => onSelect(route))}
            className={cn(
              "focus-visible:ring-ring relative z-10 flex shrink-0 cursor-pointer items-center whitespace-nowrap transition-colors duration-200 ease-out focus-visible:ring-2 focus-visible:outline-none",
              isLine
                ? "min-h-11 rounded-md px-2.5 text-sm font-semibold focus-visible:ring-inset"
                : "rounded-lg border border-transparent px-2 py-1.5 text-[13px] font-medium md:rounded-full md:border-0 @2xl/appheader:px-3 @2xl/appheader:text-sm @6xl/appheader:gap-2 @6xl/appheader:px-4",
              isActive ? "text-foreground" : "text-muted-foreground hover:text-foreground",
              !isLine &&
                !isActive &&
                "hover:border-border/60 hover:bg-muted/50 md:hover:bg-transparent",
            )}
          >
            <span className="inline-flex items-center @6xl/appheader:gap-2">
              <Icon
                aria-hidden="true"
                className={cn(
                  "hidden size-4 shrink-0 transition-colors duration-200 ease-out @6xl/appheader:block",
                  isActive ? "text-foreground" : "text-muted-foreground",
                )}
              />
              {pivot.label}
            </span>
          </a>
        );
      })}
    </nav>
  );
}
