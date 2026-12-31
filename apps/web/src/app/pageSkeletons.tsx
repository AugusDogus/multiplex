/** The parts of a title's page and of rows of posters, while what is in them is on its way. */
import type { ReactNode } from "react";
import { Skelly } from "use-skelly/react";
import type { MediaItem } from "../client/library";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard, type PosterCardShape } from "../components/v1/MediaPosterCard";
import { cn } from "../lib/utils";
import { HeroFrame } from "./Hero";
import { GridSkelly } from "./Loading";

const several = <A,>(count: number, draw: (index: number) => A) =>
  Array.from({ length: count }, (_, index) => draw(index));

const Bone = ({ className }: { readonly className: string }) => (
  <div className={cn("bg-muted rounded", className)} />
);

/** `wide`, what is inside runs to the edges of the page, past its margins. */
function Shimmer(props: {
  readonly label: string;
  readonly wide?: boolean;
  readonly children: ReactNode;
}) {
  return (
    // Unnamed: what it stands for has this shape already, so there is nothing to measure. It clips
    // whatever sticks out, so a wide one has to be wide itself.
    <div className={props.wide === true ? "-mx-4 md:-mx-8" : undefined}>
      <Skelly loading visual="shimmer">
        <div aria-busy="true">
          <span className="sr-only" role="status">
            {props.label}
          </span>
          {props.children}
        </div>
      </Skelly>
    </div>
  );
}

/** Rows of cards under their names, as on a library's Recommended tab. */
export function RowsSkelly(props: {
  readonly shape: PosterCardShape;
  readonly label: string;
  readonly rows?: number;
  readonly cards?: number | undefined;
}) {
  return (
    <Shimmer wide label={props.label}>
      <div className="flex flex-col gap-8 md:gap-10">
        {several(props.rows ?? 3, (row) => (
          <MediaCarousel key={row} header={<Bone className="h-8 w-56" />}>
            {several(props.cards ?? 12, (card) => (
              <MediaPosterCard
                key={card}
                title={["A Placeholder", "Placeholder", "A Longer Placeholder"][card % 3] ?? ""}
                subtitle="2025"
                shape={props.shape}
                skeleton
                onOpen={() => {}}
              />
            ))}
          </MediaCarousel>
        ))}
      </div>
    </Shimmer>
  );
}

const within = (count: number | undefined, most: number, otherwise: number) =>
  Math.min(most, Math.max(1, count ?? otherwise));

function SeasonsSkelly(props: { readonly count: number | undefined }) {
  return (
    <section className="flex flex-col gap-4 px-4 md:px-8">
      <Bone className="h-8 w-28" />
      <div className="flex gap-4 pb-2">
        {several(within(props.count, 10, 5), (index) => (
          <div key={index} className="flex w-40 shrink-0 flex-col gap-3">
            <Bone className="aspect-2/3 rounded-xl" />
            <div className="flex flex-col gap-1">
              <Bone className="my-0.5 h-4 w-24" />
              <Bone className="my-0.5 h-3 w-16" />
            </div>
          </div>
        ))}
      </div>
    </section>
  );
}

function EpisodesSkelly(props: { readonly count: number | undefined }) {
  return (
    <section className="flex flex-col gap-4">
      <Bone className="h-8 w-32" />
      <div className="grid gap-3 sm:grid-cols-2 sm:gap-5 xl:grid-cols-3">
        {several(within(props.count, 12, 6), (index) => (
          <div key={index} className="flex min-w-0 gap-3 sm:flex-col">
            <Bone className="aspect-video w-[132px] shrink-0 self-start rounded-lg sm:w-full sm:rounded-xl" />
            <div className="flex min-w-0 flex-1 flex-col justify-center gap-1 py-0.5 sm:justify-start sm:py-0">
              <Bone className="my-0.5 h-4 w-3/4" />
              <Bone className="my-0.5 h-3 w-24" />
              <Bone className="my-1 h-3 w-full sm:h-4" />
              <Bone className="my-1 h-3 w-2/3 sm:h-4" />
            </div>
          </div>
        ))}
      </div>
    </section>
  );
}

/** The rows of a list of songs. */
export function SongsSkelly(props: {
  readonly count?: number | undefined;
  readonly label: string;
}) {
  return (
    <Shimmer label={props.label}>
      {several(within(props.count, 14, 8), (index) => (
        <div key={index} className="flex min-h-12 items-center gap-3 px-2 py-1.5">
          <div className="flex w-7 shrink-0 justify-center">
            <Bone className="size-4" />
          </div>
          <Bone className={cn("h-4", ["w-48", "w-36", "w-56"][index % 3])} />
          <Bone className="ml-auto h-4 w-10" />
        </div>
      ))}
    </Shimmer>
  );
}

/** The rows of a playlist of films or episodes. */
export function PlaylistSkelly(props: {
  readonly count: number | undefined;
  readonly label: string;
}) {
  return (
    <Shimmer label={props.label}>
      {several(within(props.count, 14, 8), (index) => (
        <div key={index} className="flex items-center gap-3 px-2 py-1.5">
          <Bone className="size-4" />
          <Bone className="aspect-2/3 w-10 sm:w-12" />
          <div className="flex flex-1 flex-col gap-2">
            <Bone className={cn("h-4", ["w-48", "w-36", "w-56"][index % 3])} />
            <Bone className="h-3 w-16" />
          </div>
          <Bone className="hidden h-4 w-12 sm:block" />
        </div>
      ))}
    </Shimmer>
  );
}

/** What a show, a season, an album or an artist holds, in the shape it will have. */
export function ChildrenSkelly(props: { readonly of: MediaItem; readonly label: string }) {
  const { of: item, label } = props;
  switch (item.type) {
    case "show":
      return (
        <Shimmer wide label={label}>
          <SeasonsSkelly count={item.childCount} />
        </Shimmer>
      );
    case "season":
      return (
        <Shimmer label={label}>
          <EpisodesSkelly count={item.leafCount} />
        </Shimmer>
      );
    case "album":
      return (
        <section className="flex flex-col gap-4">
          <Bone className="h-8 w-44" />
          <SongsSkelly count={item.leafCount} label={label} />
        </section>
      );
    case "photoalbum":
      return (
        <section className="flex flex-col gap-4">
          <Bone className="h-8 w-32" />
          <GridSkelly name="multiplex-photos" shape="photo" label={label} />
        </section>
      );
    default:
      return <RowsSkelly shape="square" rows={1} cards={item.childCount} label={label} />;
  }
}

/** The page of a title that only its address has named, so what it is comes with the answer. */
export function DetailsSkelly() {
  return (
    <div className="min-w-0 flex-1 px-4 pb-24 md:px-8 lg:pt-4 lg:pb-8">
      <Shimmer wide label="Loading this title">
        <div className="flex flex-col gap-6 px-4 md:px-8 lg:gap-8">
          <HeroFrame
            backdrop={undefined}
            cover={<Bone className="aspect-2/3 rounded-lg lg:rounded-xl" />}
            words={
              <>
                <div className="hidden gap-2 lg:flex">
                  <Bone className="h-5 w-14" />
                  <Bone className="h-5 w-20" />
                </div>
                <Bone className="h-7 w-4/5 lg:h-15 lg:w-3/4" />
                <Bone className="h-5 w-3/5 lg:w-1/3" />
                <Bone className="h-4 w-2/5 lg:w-1/4" />
              </>
            }
          >
            <div className="flex gap-2">
              <Bone className="h-11 flex-1 rounded-md lg:h-9 lg:w-24 lg:flex-none" />
              <Bone className="size-11 rounded-md lg:h-9 lg:w-40" />
              <Bone className="size-11 rounded-md lg:size-9" />
              <Bone className="size-11 rounded-md lg:size-9" />
            </div>
            <div className="hidden max-w-xl flex-col gap-2 lg:flex">
              <Bone className="h-4 w-full" />
              <Bone className="h-4 w-full" />
              <Bone className="h-4 w-2/3" />
            </div>
          </HeroFrame>
          <Bone className="h-32 rounded-xl lg:hidden" />
          <div className="flex gap-5 md:gap-6">
            {several(12, (index) => (
              <div key={index} className="flex w-24 shrink-0 flex-col items-center gap-3">
                <Bone className="size-24 rounded-full" />
                <Bone className="h-4 w-20" />
              </div>
            ))}
          </div>
        </div>
      </Shimmer>
    </div>
  );
}
