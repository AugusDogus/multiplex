import type { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { ProblemCard } from "../components/ui/problem";
import { dockedClass } from "./Dock";

/** Something that the page lacks as a whole. It stays until it is dismissed or settled. */
export function PageNotice(props: {
  readonly problem: Problem | null;
  readonly onDismiss: () => void;
}) {
  const { problem } = props;
  if (problem === null) return null;
  return (
    <div className={dockedClass}>
      <ProblemCard problem={problem}>
        <Button type="button" variant="ghost" size="sm" onClick={props.onDismiss}>
          Dismiss
        </Button>
      </ProblemCard>
    </div>
  );
}
