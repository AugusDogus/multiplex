import { ChevronLeft, ChevronRight } from "lucide-react";
import {
  Children,
  isValidElement,
  type ReactNode,
  useEffect,
  useMemo,
  useRef,
  useState,
} from "react";
import { Button } from "~/components/ui/button";
import { cn } from "~/lib/utils";

interface MediaCarouselProps {
  readonly children: ReactNode;
  readonly header?: ReactNode;
  readonly className?: string;
}

function getScrollButtonState(element: HTMLElement) {
  const maxScrollLeft = element.scrollWidth - element.clientWidth;
  return {
    canGoToPrev: element.scrollLeft > 1,
    canGoToNext: element.scrollLeft < maxScrollLeft - 1,
  };
}

export function MediaCarousel({ children, header, className }: MediaCarouselProps) {
  const scrollRef = useRef<HTMLDivElement>(null);
  const [canGoToPrev, setCanGoToPrev] = useState(false);
  const [canGoToNext, setCanGoToNext] = useState(false);

  function updateScrollButtons() {
    const element = scrollRef.current;
    if (!element) return;
    const next = getScrollButtonState(element);
    setCanGoToPrev(next.canGoToPrev);
    setCanGoToNext(next.canGoToNext);
  }

  function scrollByPage(direction: -1 | 1) {
    const element = scrollRef.current;
    if (!element) return;
    const distance = Math.max(element.clientWidth * 0.8, 240);
    element.scrollBy({ left: direction * distance, behavior: "smooth" });
  }

  // Same children, same slides: showing or hiding the scroll buttons redraws no cards.
  const slides = useMemo(() => Children.toArray(children), [children]);

  // Slides have fixed widths, so only their number and the row's own width change what fits. The
  // observer reports after layout (first on observing), so measuring here never forces one.
  useEffect(() => {
    const element = scrollRef.current;
    if (!element) return;
    const observer = new ResizeObserver(updateScrollButtons);
    observer.observe(element);
    return () => observer.disconnect();
  }, [slides.length]);

  return (
    // Rows out of view are not styled, laid out or painted; 22rem, or 16.5 on a phone, is about what a poster row takes
    // until it has been seen, and its real height after that. The browser also clips a row to its
    // box, so the margin keeps focus rings whole and lets `nearViewport` see cards 600px past it.
    <section
      className={cn(
        "flex flex-col gap-y-3 sm:gap-y-4 [contain-intrinsic-block-size:auto_22rem] max-sm:[contain-intrinsic-block-size:auto_16.5rem] [content-visibility:auto] [overflow-clip-margin:600px]",
        className,
      )}
    >
      {header ? (
        <div className="flex items-center justify-between gap-4 px-4 md:px-8">
          <div className="min-w-0 flex-1">{header}</div>
          {canGoToPrev || canGoToNext ? (
            <div className="hidden shrink-0 items-center gap-1 md:flex">
              <Button
                type="button"
                variant="outline"
                size="icon"
                className="size-8"
                onClick={() => scrollByPage(-1)}
                disabled={!canGoToPrev}
                aria-label="Scroll left"
              >
                <ChevronLeft />
              </Button>
              <Button
                type="button"
                variant="outline"
                size="icon"
                className="size-8"
                onClick={() => scrollByPage(1)}
                disabled={!canGoToNext}
                aria-label="Scroll right"
              >
                <ChevronRight />
              </Button>
            </div>
          ) : null}
        </div>
      ) : null}
      <div
        ref={scrollRef}
        onScroll={updateScrollButtons}
        className="scrollbar-hide flex w-full max-w-full gap-2 sm:gap-4 overflow-x-auto overscroll-x-contain px-4 pb-4 [-webkit-overflow-scrolling:touch] md:px-8"
      >
        {slides.map((slide) => (
          <div key={isValidElement(slide) ? slide.key : undefined} className="min-w-0 shrink-0">
            {slide}
          </div>
        ))}
      </div>
    </section>
  );
}
