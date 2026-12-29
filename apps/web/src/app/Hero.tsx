/** The top of a title's page, and of a list's: art behind a cover, what it is, and what to do with it. */
import { Play } from "lucide-react";
import { type ReactNode, useState } from "react";
import type { Problem } from "../client/problem";
import { ProblemText } from "../components/ui/problem";
import { cn } from "../lib/utils";

export function HeroFrame(props: {
  readonly backdrop: string | undefined;
  /** The poster, and what stands under it. */
  readonly cover: ReactNode;
  readonly words: ReactNode;
  /** The buttons, and what stands under them. */
  readonly children: ReactNode;
}) {
  return (
    <section className="relative isolate -mx-4 overflow-hidden md:-mx-8 lg:mx-0 lg:rounded-2xl">
      {props.backdrop ? (
        <img
          src={props.backdrop}
          alt=""
          decoding="async"
          className="absolute inset-0 -z-20 size-full object-cover"
        />
      ) : null}
      <div className="from-background via-background/96 to-background/75 lg:via-background/90 lg:to-background/40 absolute inset-0 -z-10 bg-linear-to-t lg:bg-linear-to-r" />
      <div className="from-background via-background/30 absolute inset-0 -z-10 hidden bg-linear-to-t to-transparent lg:block" />

      <div className="grid grid-cols-[108px_minmax(0,1fr)] gap-4 px-4 py-5 md:px-8 lg:grid-cols-[220px_minmax(0,48rem)] lg:grid-rows-[auto_1fr] lg:gap-x-6 lg:gap-y-5 lg:p-8">
        <div className="flex flex-col gap-2 self-start lg:row-span-2 lg:gap-3">{props.cover}</div>
        <div className="flex min-w-0 flex-col justify-center gap-2 self-center lg:self-start">
          {props.words}
        </div>
        <div className="col-span-2 flex min-w-0 flex-col gap-5 lg:col-span-1">{props.children}</div>
      </div>
    </section>
  );
}

const posterShapes = {
  poster: "aspect-2/3",
  square: "aspect-square",
  photo: "aspect-4/3",
  wide: "aspect-video",
} as const;
export type PosterShape = keyof typeof posterShapes;

export function Poster(props: {
  readonly src: string | undefined;
  readonly title: string;
  readonly shape: PosterShape;
}) {
  const { src, title } = props;
  const [failed, setFailed] = useState<string | undefined>(undefined);
  return (
    <div
      className={cn(
        "bg-muted ring-border relative overflow-hidden rounded-lg shadow-2xl ring-1 lg:rounded-xl",
        posterShapes[props.shape],
      )}
    >
      {src && src !== failed ? (
        <img
          src={src}
          alt={`${title} poster`}
          decoding="async"
          className="size-full object-cover"
          onError={() => setFailed(src)}
        />
      ) : (
        <div className="flex size-full items-center justify-center">
          <Play className="text-muted-foreground size-10 lg:size-12" />
        </div>
      )}
    </div>
  );
}

/** As tall as Play beside it, at every width. */
export const heroButton = "min-h-11 min-w-11 lg:min-h-0 lg:min-w-0";

/** A button with words, of which a phone shows only the icon, so that the row stays one line. */
export const worded = "min-h-11 min-w-11 lg:min-h-0";
export const words = "sr-only sm:not-sr-only";

/** Why one of the hero's buttons did not do what it says, on a line of its own under them. */
export function ActionProblem({ problem }: { readonly problem: Problem | undefined }) {
  return problem === undefined ? null : <ProblemText problem={problem} className="basis-full" />;
}
