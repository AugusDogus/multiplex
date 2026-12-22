import { ChevronLeft, ChevronRight } from "lucide-react";
import { Children, isValidElement, type ReactNode, type UIEvent, useRef, useState } from "react";
import { Button } from "~/components/ui/button";
import { cn } from "~/lib/utils";

interface MediaCarouselProps {
  readonly children: ReactNode;
  readonly header?: ReactNode;
  readonly className?: string;
  readonly gapClassName?: string;
}

function getScrollButtonState(element: HTMLElement) {
  const maxScrollLeft = element.scrollWidth - element.clientWidth;
  return {
    canGoToPrev: element.scrollLeft > 1,
    canGoToNext: element.scrollLeft < maxScrollLeft - 1,
  };
}

export function MediaCarousel({
  children,
  header,
  className,
  gapClassName = "gap-4",
}: MediaCarouselProps) {
  const scrollRef = useRef<HTMLDivElement>(null);
  const [canGoToPrev, setCanGoToPrev] = useState(false);
  const [canGoToNext, setCanGoToNext] = useState(false);

  function updateScrollButtons() {
    const element = scrollRef.current;
    if (!element) return;
    const next = getScrollButtonState(element);
    setCanGoToPrev((current) => (current === next.canGoToPrev ? current : next.canGoToPrev));
    setCanGoToNext((current) => (current === next.canGoToNext ? current : next.canGoToNext));
  }

  function handleScroll(_event: UIEvent<HTMLDivElement>) {
    updateScrollButtons();
  }

  function scrollByPage(direction: -1 | 1) {
    const element = scrollRef.current;
    if (!element) return;
    const distance = Math.max(element.clientWidth * 0.8, 240);
    element.scrollBy({ left: direction * distance, behavior: "smooth" });
  }

  const slides = Children.toArray(children);

  return (
    <section className={cn("flex flex-col gap-y-4", className)}>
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
        ref={(node) => {
          scrollRef.current = node;
          if (node) {
            const next = getScrollButtonState(node);
            setCanGoToPrev(next.canGoToPrev);
            setCanGoToNext(next.canGoToNext);
          }
        }}
        onScroll={handleScroll}
        onLoadCapture={updateScrollButtons}
        className={cn(
          "scrollbar-hide flex w-full max-w-full overflow-x-auto overscroll-x-contain px-4 pb-4 [-webkit-overflow-scrolling:touch] md:px-8",
          gapClassName,
        )}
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
