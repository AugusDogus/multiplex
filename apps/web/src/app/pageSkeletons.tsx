/** The parts of a title's page and of rows of posters, while what is in them is on its way. */
import { type ReactNode, type RefObject, useRef } from "react";
import { Skelly } from "use-skelly/react";
import type { MediaItem } from "../client/library";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard, type PosterCardShape } from "../components/v1/MediaPosterCard";
import { cn } from "../lib/utils";
import { useCellsToFill } from "./fillWindow";
import { HeroFrame } from "./Hero";
import { shelfPosterWidth, tileGridClass } from "./gridClass";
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
  /** How many there are to draw. They are measured once, so another number is another skeleton. */
  readonly drawn?: number;
  readonly children: ReactNode;
}) {
  return (
    // Unnamed: what it stands for has this shape already, so there is nothing to measure. It clips
    // whatever sticks out, so a wide one has to be wide itself.
    <div className={props.wide === true ? "-mx-4 md:-mx-8" : undefined}>
      <Skelly key={props.drawn} loading visual="shimmer">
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

function Shelves(props: {
  readonly list?: RefObject<HTMLDivElement | null>;
  readonly shape: PosterCardShape;
  readonly rows: number;
  readonly cards?: number | undefined;
}) {
  return (
    <div ref={props.list} className="flex flex-col gap-4 sm:gap-8 md:gap-10">
      {several(props.rows, (row) => (
        <MediaCarousel
          key={row}
          header={<Bone className={cn("h-7 sm:h-8", ["w-56", "w-40", "w-48"][row % 3])} />}
        >
          {several(props.cards ?? 14, (card) => (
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
  );
}

/** Rows of cards under their names, as on Home and a library's Recommended tab. */
export function RowsSkelly(props: {
  readonly shape: PosterCardShape;
  readonly label: string;
  /** Without it, as many as it takes to get past the bottom of the window. */
  readonly rows?: number;
  readonly cards?: number | undefined;
  /** How many there are on the lowest window. */
  readonly least?: number;
}) {
  const list = useRef<HTMLDivElement>(null);
  const toFill = useCellsToFill(list, props.least);
  const rows = props.rows ?? toFill;
  return (
    <Shimmer wide label={props.label} drawn={rows}>
      <Shelves list={list} shape={props.shape} rows={rows} cards={props.cards} />
    </Shimmer>
  );
}

function SeasonsSkelly(props: { readonly count: number | undefined }) {
  return (
    <section className="flex flex-col gap-4 px-4 md:px-8">
      <Bone className="h-7 w-28 sm:h-8" />
      <div className="flex gap-2 pb-2 sm:gap-4">
        {several(Math.min(props.count ?? 5, 14), (index) => (
          <div key={index} className={cn("flex shrink-0 flex-col gap-3", shelfPosterWidth)}>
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

function EpisodesSkelly(props: { readonly label: string }) {
  const grid = useRef<HTMLDivElement>(null);
  const count = useCellsToFill(grid);
  return (
    <Shimmer label={props.label} drawn={count}>
      <section className="flex flex-col gap-4">
        <Bone className="h-8 w-32" />
        <div ref={grid} className="grid gap-3 sm:grid-cols-2 sm:gap-5 xl:grid-cols-3">
          {several(count, (index) => (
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
    </Shimmer>
  );
}

/** The rows of a list of songs. */
export function SongsSkelly(props: { readonly label: string }) {
  const list = useRef<HTMLDivElement>(null);
  const count = useCellsToFill(list);
  return (
    <Shimmer label={props.label} drawn={count}>
      <div ref={list}>
        {several(count, (index) => (
          <div key={index} className="flex min-h-12 items-center gap-3 px-2 py-1.5">
            <div className="flex w-7 shrink-0 justify-center">
              <Bone className="size-4" />
            </div>
            <Bone className={cn("h-4", ["w-48", "w-36", "w-56"][index % 3])} />
            <Bone className="ml-auto h-4 w-10" />
          </div>
        ))}
      </div>
    </Shimmer>
  );
}

/** The rows of a playlist of films or episodes. */
export function PlaylistSkelly(props: {
  readonly label: string;
  /** Whether each has a number, as in a playlist. */
  readonly numbered?: boolean;
}) {
  const list = useRef<HTMLDivElement>(null);
  const count = useCellsToFill(list);
  return (
    <Shimmer label={props.label} drawn={count}>
      <div ref={list}>
        {several(count, (index) => (
          <div key={index} className="flex items-center gap-3 px-2 py-1.5">
            {props.numbered === false ? null : <Bone className="size-4" />}
            <Bone className="aspect-2/3 w-10 sm:w-12" />
            <div className="flex flex-1 flex-col gap-2">
              <Bone className={cn("h-4", ["w-48", "w-36", "w-56"][index % 3])} />
              <Bone className="h-3 w-16" />
            </div>
            <Bone className="hidden h-4 w-12 sm:block" />
          </div>
        ))}
      </div>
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
      return <EpisodesSkelly label={label} />;
    case "album":
      return (
        <section className="flex flex-col gap-4">
          <Bone className="h-8 w-44" />
          <SongsSkelly label={label} />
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

/**
 * What goes on under the one row of a show's seasons or an artist's albums, down to the bottom of
 * the window. The other lists fill it by themselves.
 */
export function BelowSkelly(props: { readonly of: MediaItem; readonly label: string }) {
  const { type } = props.of;
  if (type === "season" || type === "album" || type === "photoalbum") return null;
  return <RowsSkelly shape={type === "show" ? "poster" : "square"} label={props.label} least={1} />;
}

/** The page of a title that only its address has named, so what it is comes with the answer. */
export function DetailsSkelly() {
  const list = useRef<HTMLDivElement>(null);
  const rows = useCellsToFill(list, 1);
  return (
    <div className="min-w-0 flex-1 px-4 pb-24 md:px-8 lg:pt-4 lg:pb-8">
      <Shimmer wide label="Loading this title" drawn={rows}>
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
          <div className="-mx-4 md:-mx-8">
            <Shelves list={list} shape="poster" rows={rows} />
          </div>
        </div>
      </Shimmer>
    </div>
  );
}

/** What was found, before it is: a small picture and two lines each. */
export function FoundSkelly() {
  const list = useRef<HTMLDivElement>(null);
  const rows = useCellsToFill(list);
  return (
    <Shimmer label="Searching your servers" drawn={rows}>
      <Bone className="mb-2 h-6 w-28" />
      <div ref={list}>
        {several(rows, (index) => (
          <div key={index} className="flex min-h-14 items-center gap-3 py-2">
            <Bone className="h-10 w-7 shrink-0" />
            <div className="flex flex-col gap-1.5">
              <Bone className={cn("h-4", ["w-44", "w-32", "w-52"][index % 3])} />
              <Bone className="h-3 w-28" />
            </div>
          </div>
        ))}
      </div>
    </Shimmer>
  );
}

/** The TV guide, before anybody knows its channels. */
export function GuideSkelly({ label }: { readonly label: string }) {
  const list = useRef<HTMLDivElement>(null);
  const rows = useCellsToFill(list);
  return (
    <Shimmer label={label} drawn={rows}>
      <div className="bg-card overflow-hidden rounded-xl border">
        <div className="h-8" />
        <div ref={list}>
          {several(rows, (index) => (
            <div key={index} className="flex h-22 border-t lg:h-16">
              <div className="flex w-24 shrink-0 items-center justify-center border-r p-2 lg:w-56">
                <Bone className="h-10 w-16" />
              </div>
              <div className="flex flex-1 gap-1 p-0.5">
                <Bone className="w-1/4 rounded-md" />
                <Bone className="w-1/3 rounded-md" />
                <Bone className="flex-1 rounded-md" />
              </div>
            </div>
          ))}
        </div>
      </div>
    </Shimmer>
  );
}

/** The head of a library on a phone is known later than its tabs. */
export const TabsSkelly = () => (
  <Shimmer label="Loading this library">
    <div className="flex h-11 items-center gap-5 px-4">
      {several(4, (index) => (
        <Bone key={index} className="h-4 w-20 shrink-0" />
      ))}
    </div>
  </Shimmer>
);

/** The pills of a library's filters, its order and how much is in it. */
export const ControlsSkelly = () => (
  <Shimmer label="Loading what to filter by">
    <div className="flex h-8 items-center gap-2">
      <Bone className="h-8 w-20 rounded-full md:h-5 md:w-12 md:rounded-sm" />
      <Bone className="h-8 w-24 rounded-full md:h-5 md:w-20 md:rounded-sm" />
      <Bone className="ml-auto h-4 w-8 md:ml-0 md:h-5 md:w-16" />
    </div>
  </Shimmer>
);

/** Categories to browse: as many as there can be, or enough to fill the window. */
export function TilesSkelly(props: { readonly count?: number; readonly label: string }) {
  const grid = useRef<HTMLDivElement>(null);
  const toFill = useCellsToFill(grid);
  const count = props.count ?? toFill;
  return (
    <Shimmer label={props.label} drawn={count}>
      <div ref={grid} className={tileGridClass}>
        {several(count, (index) => (
          <Bone key={index} className="aspect-2/1 rounded-lg" />
        ))}
      </div>
    </Shimmer>
  );
}
