import { Check, Share2 } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { ActionProblem, worded, words } from "./Hero";
import { Route } from "./router";

/** Copies the address of a page, for somebody else to open. */
export function ShareButton({ route }: { readonly route: Route }) {
  const [state, setState] = useState<"Idle" | "Copied" | "Refused">("Idle");
  const timer = useRef<number | undefined>(undefined);
  useEffect(() => () => window.clearTimeout(timer.current), []);

  async function copy() {
    const copied = await (navigator.clipboard
      ?.writeText(Route.href(route, window.location.origin))
      .then(
        () => true,
        () => false,
      ) ?? Promise.resolve(false));
    setState(copied ? "Copied" : "Refused");
    window.clearTimeout(timer.current);
    timer.current = window.setTimeout(() => setState("Idle"), 2500);
  }

  return (
    <>
      <Button
        type="button"
        variant={state === "Copied" ? "secondary" : "outline"}
        size="lg"
        className={worded}
        title="Share"
        aria-label={state === "Copied" ? "Link copied" : "Copy share link"}
        onClick={() => void copy()}
      >
        {state === "Copied" ? <Check /> : <Share2 />}
        <span className={words}>{state === "Copied" ? "Copied" : "Share"}</span>
      </Button>
      <ActionProblem
        problem={
          state === "Refused"
            ? Problem.say("This browser did not allow copying. Copy the address bar instead.")
            : undefined
        }
      />
    </>
  );
}
