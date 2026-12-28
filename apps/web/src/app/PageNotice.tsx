import type { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { ProblemDetails } from "../components/ui/problem";

/** Something that went wrong, above the page. It stays until it is dismissed or settled. */
export function PageNotice(props: {
  readonly problem: Problem | null;
  readonly onDismiss: () => void;
}) {
  const { problem } = props;
  if (problem === null) return null;
  return (
    <div
      className="border-destructive/30 bg-destructive/10 mx-4 mt-4 flex items-start justify-between gap-3 rounded-xl border py-2 pr-2 pl-4 text-sm md:mx-8"
      role="alert"
    >
      <div className="min-w-0 py-1">
        <p className="text-pretty">{problem.text}</p>
        <ProblemDetails problem={problem} />
      </div>
      <Button type="button" variant="ghost" size="sm" onClick={props.onDismiss}>
        Dismiss
      </Button>
    </div>
  );
}
