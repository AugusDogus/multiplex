/** What stays at the bottom of the window while the page scrolls: the music, and what was just done. */
import { Check } from "lucide-react";
import { type ReactNode, useEffect } from "react";
import { Button } from "../components/ui/button";
import { ProblemCard } from "../components/ui/problem";
import type { Notices } from "./useNotice";

/** Around a card here, whose own color lets the page through. */
export const dockedClass = "bg-popover pointer-events-auto w-full max-w-xl rounded-xl shadow-lg";

const doneShownMs = 4_000;

export function Dock(props: {
  readonly notices: Notices;
  /** What is said of the server or the page as a whole. In the page it would push all else down. */
  readonly above?: ReactNode;
  readonly children: ReactNode;
}) {
  const { problem, done, dismiss, forget } = props.notices;

  useEffect(() => {
    if (done === null) return;
    const timer = setTimeout(forget, doneShownMs);
    return () => clearTimeout(timer);
  }, [done, forget]);

  return (
    <div className="sticky bottom-[calc(--spacing(16)+env(safe-area-inset-bottom))] z-30 mx-2 mt-auto md:bottom-2 md:has-[>section]:mb-2">
      {/* Above the music and over the page, which stays where it is. */}
      <div className="pointer-events-none absolute inset-x-0 bottom-full flex flex-col items-center gap-2 pb-2">
        {props.above}
        {problem === null ? null : (
          <div className={dockedClass}>
            <ProblemCard problem={problem}>
              <Button type="button" variant="ghost" size="sm" onClick={dismiss}>
                Dismiss
              </Button>
            </ProblemCard>
          </div>
        )}
        <div role="status" className="flex max-w-full justify-center">
          {done === null ? null : (
            <p className="bg-popover text-popover-foreground flex min-w-0 items-center gap-2 rounded-full border px-3.5 py-2 text-sm shadow-lg">
              <Check aria-hidden="true" className="size-4 shrink-0" />
              <span className="truncate">{done.text}</span>
            </p>
          )}
        </div>
      </div>
      {props.children}
    </div>
  );
}
