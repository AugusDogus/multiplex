/** What the player says when no picture comes, and the way to ask for it again. */
import { useEffect, useRef, useState } from "react";
import type { Problem } from "../../client/problem";
import { cn } from "~/lib/utils";
import { Button } from "./button";
import { ProblemText } from "./problem";

/** `Waiting`: the picture stands still for data. `Stopped`: nothing more comes by itself. */
export type Flow = "Playing" | "Waiting" | "Stopped";

/** Shorter than this, a wait is the ordinary one after a seek. */
const waitsAfterMs = 1_000;
/** How long a viewer looks at a spinner before it says something. */
const saysAfterMs = 8_000;

const slow: Problem = {
  text: "The server is taking a long time to answer. Multiplex keeps trying.",
};

// The codes of MediaError, which only browsers define.
const networkError = 2;
const notSupported = 4;

/** Why the media element gave up. `hasOpened`: it played something of this title before. */
export function unplayable(
  error: { readonly code: number; readonly message: string } | undefined,
  hasOpened: boolean,
): Problem {
  // A file asked for again fails as "not supported" when nobody answers.
  const isGone = error?.code === networkError || (hasOpened && error?.code === notSupported);
  return {
    text: isGone
      ? "Playback stopped because the server no longer answers."
      : "This browser cannot play this file. Try another quality in the settings, or another browser.",
    ...(error === undefined ? {} : { details: `Media error ${error.code}: ${error.message}` }),
  };
}

/** Follows how playback flows, and answers with what there is to say about it. */
export function useTrouble(
  playback: {
    readonly isStuck: boolean;
    readonly ended: boolean;
    readonly failure: Problem | null;
  },
  onFlow: ((flow: Flow) => void) | undefined,
): Problem | null {
  const { isStuck, ended, failure } = playback;
  const [stuck, setStuck] = useState<"No" | "Waits" | "Long">("No");
  useEffect(() => {
    setStuck("No");
    if (!isStuck) return;
    const waits = setTimeout(() => setStuck("Waits"), waitsAfterMs);
    const says = setTimeout(() => setStuck("Long"), saysAfterMs);
    return () => {
      clearTimeout(waits);
      clearTimeout(says);
    };
  }, [isStuck]);

  const hasStopped = ended || failure !== null;
  const flow: Flow = hasStopped ? "Stopped" : stuck === "No" ? "Playing" : "Waiting";
  const tell = useRef(onFlow);
  tell.current = onFlow;
  useEffect(() => tell.current?.(flow), [flow]);
  return failure ?? (stuck === "Long" ? slow : null);
}

/** On a ground of its own, since the picture behind it can be of any brightness. */
export function Trouble(props: {
  readonly problem: Problem;
  readonly hasStopped: boolean;
  /** Resolves to why it did not start again, if it did not. */
  readonly onRetry: (() => Promise<Problem | undefined>) | undefined;
  readonly onFailed: (problem: Problem) => void;
}) {
  const { onRetry } = props;
  const [retrying, setRetrying] = useState(false);
  const isOpen = useRef(true);
  useEffect(() => {
    isOpen.current = true;
    return () => {
      isOpen.current = false;
    };
  }, []);

  async function retry() {
    if (onRetry === undefined) return;
    setRetrying(true);
    const problem = await onRetry();
    if (problem !== undefined) props.onFailed(problem);
    if (isOpen.current) setRetrying(false);
  }

  return (
    <div className="flex max-w-2xl items-start justify-between gap-4 self-center rounded-xl border border-white/15 bg-black/90 px-4 py-3 shadow-2xl">
      <ProblemText
        problem={props.problem}
        className={cn("py-1", props.hasStopped ? "text-red-200" : "text-white")}
      />
      {onRetry === undefined ? null : (
        <Button
          type="button"
          variant="secondary"
          size="sm"
          loading={retrying}
          onClick={() => void retry()}
        >
          Try Again
        </Button>
      )}
    </div>
  );
}
