/** What shows when drawing the app went wrong, in place of an empty window. */
import { Command, House, RotateCw } from "lucide-react";
import { Component, type ReactNode, useEffect } from "react";
import { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { ProblemDetails } from "../components/ui/problem";
import { PageTitle } from "./PageTitle";
import { Route } from "./router";

type Crash = { readonly kind: "None" } | { readonly kind: "Crashed"; readonly problem: Problem };

/** Shows `CrashPage` in place of `children` once drawing them throws. */
export class CrashGuard extends Component<
  {
    /** Starts the app over on the address it is at. */
    readonly onStartOver: () => void;
    readonly children: ReactNode;
  },
  Crash
> {
  override state: Crash = { kind: "None" };

  static getDerivedStateFromError(error: unknown): Crash {
    return { kind: "Crashed", problem: crashProblem(error) };
  }

  override render() {
    return this.state.kind === "Crashed" ? (
      <CrashPage problem={this.state.problem} onStartOver={this.props.onStartOver} />
    ) : (
      this.props.children
    );
  }
}

const crashProblem = (error: unknown) =>
  Problem.of({
    message: "This page stopped working. You are still signed in.",
    detail: error instanceof Error ? `${error.name}: ${error.message}` : String(error),
  });

function CrashPage(props: { readonly problem: Problem; readonly onStartOver: () => void }) {
  const { problem, onStartOver } = props;
  // Nothing else is left to follow Back and Forward.
  useEffect(() => {
    window.addEventListener("popstate", onStartOver);
    return () => window.removeEventListener("popstate", onStartOver);
  }, [onStartOver]);
  return (
    <main
      data-screen="crash"
      className="bg-background flex min-h-svh flex-col items-center justify-center p-6 md:p-10"
    >
      <PageTitle name="Something went wrong" />
      <section className="frost shadow-glass flex w-full max-w-md flex-col gap-6 rounded-2xl border bg-(--glass-card) p-6 sm:p-8">
        <div className="bg-primary/10 text-primary flex size-12 items-center justify-center rounded-xl">
          <Command aria-hidden="true" className="size-6" />
        </div>
        <div className="flex flex-col gap-2">
          <h1 role="alert" className="text-xl font-bold tracking-tight text-balance">
            Something went wrong
          </h1>
          <p className="text-muted-foreground text-sm text-pretty">{problem.text}</p>
          <ProblemDetails problem={problem} className="text-muted-foreground" />
        </div>
        <div className="flex flex-col gap-2">
          <Button type="button" onClick={onStartOver}>
            <RotateCw aria-hidden="true" className="size-4" />
            Try Again
          </Button>
          <Button variant="outline" render={<a href={Route.format(Route.home)} />}>
            <House aria-hidden="true" className="size-4" />
            Go to Home
          </Button>
        </div>
      </section>
    </main>
  );
}
