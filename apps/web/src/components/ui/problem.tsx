import type { ReactNode } from "react";
import type { Problem } from "~/client/problem";
import { cn } from "~/lib/utils";
import { Button } from "./button";

/** The technical side of a problem, closed until someone asks for it. */
export function ProblemDetails(props: { readonly problem: Problem; readonly className?: string }) {
  const { details } = props.problem;
  if (details === undefined) return null;
  return (
    <details className={cn("mt-1 text-xs opacity-80", props.className)}>
      <summary className="focus-visible:ring-ring w-fit cursor-pointer rounded-sm underline-offset-4 outline-none hover:underline focus-visible:ring-2">
        Technical details
      </summary>
      <p className="mt-1 max-h-32 overflow-y-auto font-mono wrap-anywhere whitespace-pre-wrap select-text">
        {details}
      </p>
    </details>
  );
}

/** What went wrong, in place of or beside what it was about. `children` are what to do about it. */
export function ProblemText(props: {
  readonly problem: Problem;
  readonly className?: string;
  readonly children?: ReactNode;
}) {
  return (
    <div role="alert" className={cn("text-destructive text-sm text-pretty", props.className)}>
      <p>
        {props.problem.text}
        {props.children === undefined ? null : <> {props.children}</>}
      </p>
      <ProblemDetails problem={props.problem} />
    </div>
  );
}

/** What went wrong with a page or a part of it: one look, wherever it stands. */
export function ProblemCard(props: {
  readonly problem: Problem;
  readonly className?: string;
  /** What to do about it, at the end of the card. */
  readonly children?: ReactNode;
}) {
  return (
    <div role="alert" className={cn(problemCard, props.className)}>
      <div className="min-w-0 py-1">
        <p className="text-pretty">{props.problem.text}</p>
        <ProblemDetails problem={props.problem} />
      </div>
      {props.children}
    </div>
  );
}

export const problemCard =
  "border-destructive/30 bg-destructive/10 flex items-start justify-between gap-3 rounded-xl border py-2 pr-2 pl-4 text-sm";

/** Something that did not load, and the way to ask for it again. */
export function LoadFailed(props: {
  readonly what: string;
  readonly problem: Problem;
  readonly onRetry?: (() => void) | undefined;
}) {
  const { problem, onRetry } = props;
  return (
    <ProblemCard
      problem={{ ...problem, text: `Could not load ${props.what}. ${problem.text}` }}
      className={onRetry === undefined ? "pr-4" : ""}
    >
      {onRetry === undefined ? null : (
        <Button type="button" variant="outline" size="sm" onClick={onRetry}>
          Try Again
        </Button>
      )}
    </ProblemCard>
  );
}
