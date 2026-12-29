import type { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { ProblemCard } from "../components/ui/problem";

/** Something that went wrong, above the page. It stays until it is dismissed or settled. */
export function PageNotice(props: {
  readonly problem: Problem | null;
  readonly onDismiss: () => void;
}) {
  const { problem } = props;
  if (problem === null) return null;
  return (
    <ProblemCard problem={problem} className="mx-4 mt-4 md:mx-8">
      <Button type="button" variant="ghost" size="sm" onClick={props.onDismiss}>
        Dismiss
      </Button>
    </ProblemCard>
  );
}
