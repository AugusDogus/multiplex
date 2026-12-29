/** A photo in the whole window, with the ones around it in its album. */
import { ChevronLeft, ChevronRight, Download, X } from "lucide-react";
import { Result } from "effect";
import { type PointerEvent, type ReactNode, useContext, useEffect, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import { ImageSourceContext } from "../components/ui";
import { Button } from "../components/ui/button";
import { ProblemCard, ProblemText } from "../components/ui/problem";
import { Spinner } from "../components/ui/spinner";
import { cn } from "../lib/utils";
import { useDownload } from "./download";
import { runResult } from "./run";

/** How far a finger has to go to turn to another photo. */
const swipePx = 60;

type Around = {
  readonly previous: MediaItem | undefined;
  readonly next: MediaItem | undefined;
  /** Which photo of how many this is, once the album is known. */
  readonly place: { readonly number: number; readonly count: number } | undefined;
};

/** The photos next to `photo`: those of the list it was opened from, else of its album. */
export function photosAround(photo: MediaItem, list: readonly MediaItem[]): Around {
  const photos = list.filter((item) => item.type === "photo");
  const at = photos.findIndex((item) => item.ratingKey === photo.ratingKey);
  if (at === -1) return { previous: undefined, next: undefined, place: undefined };
  return {
    previous: photos[at - 1],
    next: photos[at + 1],
    place: { number: at + 1, count: photos.length },
  };
}

function useAlbum(client: WebClient, server: VerifiedServer, photo: MediaItem) {
  const [album, setAlbum] = useState<readonly MediaItem[]>([]);
  const { parentRatingKey } = photo;
  useEffect(() => {
    if (parentRatingKey === undefined) return;
    let cancelled = false;
    // Without its album a photo still shows; there is just nothing to turn to.
    void runResult(client.children(server, parentRatingKey)).then((result) => {
      if (!cancelled && Result.isSuccess(result)) setAlbum(result.success);
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, parentRatingKey]);
  return album;
}

const viewport = () => ({
  width: window.innerWidth * devicePixelRatio,
  height: window.innerHeight * devicePixelRatio,
});

export function PhotoViewer(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly photo: MediaItem;
  /** The photos it was opened among, when they are not those of its album. */
  readonly list: readonly MediaItem[] | undefined;
  readonly onTurn: (to: MediaItem) => void;
  readonly onClose: () => void;
}) {
  const { client, server, photo } = props;
  const album = useAlbum(client, server, photo);
  const { previous, next, place } = photosAround(photo, props.list ?? album);
  const frame = useRef<HTMLElement>(null);
  const download = useDownload(client, server, photo);
  const turn = (to: MediaItem | undefined) => {
    if (to !== undefined) props.onTurn(to);
  };

  const onKey = useRef<(event: KeyboardEvent) => void>(() => {});
  onKey.current = (event) => {
    if (event.defaultPrevented || event.metaKey || event.ctrlKey || event.altKey) return;
    if (event.key === "ArrowLeft") turn(previous);
    else if (event.key === "ArrowRight") turn(next);
    else if (event.key === "Escape") props.onClose();
    else return;
    event.preventDefault();
  };
  useEffect(() => {
    const listener = (event: KeyboardEvent) => onKey.current(event);
    window.addEventListener("keydown", listener);
    // What had the focus is behind this now.
    frame.current?.focus();
    return () => window.removeEventListener("keydown", listener);
  }, []);
  const swipe = useSwipe((way) => turn(way === "Back" ? previous : next));

  // The neighbours are there already when the viewer turns to them.
  const loaded = [previous, photo, next].filter((item) => item !== undefined);
  return (
    <section
      ref={frame}
      tabIndex={-1}
      aria-label={`Photo: ${photo.title}`}
      className="fixed inset-0 z-50 touch-pinch-zoom overflow-hidden bg-black text-white outline-none select-none"
      {...swipe.handlers}
    >
      <div className="absolute inset-0" style={{ transform: `translateX(${swipe.offset}px)` }}>
        {loaded.map((item) => (
          <Photo
            key={item.ratingKey}
            server={server}
            photo={item}
            isShown={item.ratingKey === photo.ratingKey}
          />
        ))}
      </div>
      <header className="pointer-events-none absolute inset-x-0 top-0 flex items-start gap-4 bg-linear-to-b from-black/80 via-black/40 to-transparent px-[max(1.5rem,env(safe-area-inset-left),env(safe-area-inset-right))] pt-[max(1.5rem,env(safe-area-inset-top))] pb-12">
        <div className="min-w-0 flex-1">
          <h1 className="line-clamp-2 text-xl font-semibold wrap-anywhere">{photo.title}</h1>
          <p className="mt-1 text-sm text-white/70 tabular-nums" role="status">
            {place === undefined ? null : `${place.number} of ${place.count}`}
          </p>
        </div>
        {/* Pulled out alike on both sides, so Close sits as far from the top as from the right. */}
        <div className="pointer-events-auto -mt-2.5 -mr-2.5 flex items-center gap-1">
          {download.available ? (
            <RoundButton
              label="Download"
              isDisabled={download.state.kind === "Downloading"}
              onClick={() => void download.save()}
            >
              {download.state.kind === "Downloading" ? <Spinner /> : <Download />}
            </RoundButton>
          ) : null}
          <RoundButton label="Close" onClick={props.onClose}>
            <X />
          </RoundButton>
        </div>
      </header>
      {download.state.kind === "Failed" ? (
        <ProblemText
          problem={download.state.problem}
          className="absolute inset-x-6 bottom-6 mx-auto w-fit max-w-lg rounded-lg bg-black/85 px-4 py-3 text-red-200"
        />
      ) : null}
      {previous === undefined ? null : (
        <RoundButton
          label="Previous photo"
          className="absolute top-1/2 left-3 -translate-y-1/2 bg-black/50"
          onClick={() => turn(previous)}
        >
          <ChevronLeft />
        </RoundButton>
      )}
      {next === undefined ? null : (
        <RoundButton
          label="Next photo"
          className="absolute top-1/2 right-3 -translate-y-1/2 bg-black/50"
          onClick={() => turn(next)}
        >
          <ChevronRight />
        </RoundButton>
      )}
    </section>
  );
}

function RoundButton(props: {
  readonly label: string;
  readonly className?: string;
  readonly isDisabled?: boolean;
  readonly onClick: () => void;
  readonly children: ReactNode;
}) {
  return (
    <button
      type="button"
      aria-label={props.label}
      disabled={props.isDisabled}
      onClick={props.onClick}
      className={cn(
        "inline-flex size-11 cursor-pointer items-center justify-center rounded-full text-white/90 transition-colors hover:bg-white/15 hover:text-white focus-visible:ring-2 focus-visible:ring-white/80 focus-visible:outline-none disabled:pointer-events-none disabled:opacity-40 [&_svg]:size-5",
        props.className,
      )}
    >
      {props.children}
    </button>
  );
}

type Picture =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed" }
  | { readonly kind: "Loaded"; readonly url: string };

function Photo(props: {
  readonly server: VerifiedServer;
  readonly photo: MediaItem;
  readonly isShown: boolean;
}) {
  const { server, photo } = props;
  const source = useContext(ImageSourceContext);
  const [attempt, setAttempt] = useState(0);
  const [picture, setPicture] = useState<Picture>({ kind: "Loading" });
  // Turning a phone or resizing the window does not load the photo again.
  useEffect(() => {
    const address = Library.photoUrl(server, photo, viewport());
    if (address === undefined) return setPicture({ kind: "Failed" });
    let isLive = true;
    setPicture({ kind: "Loading" });
    void source.acquire(address).then((url) => {
      if (isLive) setPicture(url === undefined ? { kind: "Failed" } : { kind: "Loaded", url });
    });
    return () => {
      isLive = false;
      source.release(address);
    };
  }, [source, server, photo, attempt]);
  return (
    <div
      className={cn(
        "absolute inset-0 flex items-center justify-center",
        !props.isShown && "invisible",
      )}
      aria-hidden={!props.isShown}
    >
      {picture.kind === "Loaded" ? (
        <img
          src={picture.url}
          alt={photo.title}
          draggable={false}
          className="size-full object-contain"
          onError={() => setPicture({ kind: "Failed" })}
        />
      ) : picture.kind === "Loading" ? (
        <Spinner className="size-8" aria-label={`Loading ${photo.title}`} />
      ) : (
        <ProblemCard
          problem={Problem.say(
            "This photo did not load. The server may not answer, or cannot read the file.",
          )}
          className="dark mx-16 max-w-lg"
        >
          <Button
            type="button"
            variant="secondary"
            size="sm"
            onClick={() => setAttempt((n) => n + 1)}
          >
            Try Again
          </Button>
        </ProblemCard>
      )}
    </div>
  );
}

const isZoomed = () => (window.visualViewport?.scale ?? 1) > 1.01;

/** Turning photos with a finger. Two fingers zoom, and one then moves over the zoomed photo. */
function useSwipe(onSwipe: (way: "Back" | "Forward") => void) {
  const [offset, setOffset] = useState(0);
  const from = useRef<{ readonly id: number; readonly x: number }>(undefined);
  const end = () => {
    from.current = undefined;
    setOffset(0);
  };
  return {
    offset,
    handlers: {
      onPointerDown: (event: PointerEvent) => {
        if (event.pointerType !== "touch") return;
        // A second finger makes it a zoom.
        if (from.current !== undefined || isZoomed()) return end();
        from.current = { id: event.pointerId, x: event.clientX };
      },
      onPointerMove: (event: PointerEvent) => {
        if (from.current?.id === event.pointerId) setOffset(event.clientX - from.current.x);
      },
      onPointerUp: (event: PointerEvent) => {
        if (from.current?.id !== event.pointerId) return;
        const by = event.clientX - from.current.x;
        end();
        if (Math.abs(by) >= swipePx) onSwipe(by > 0 ? "Back" : "Forward");
      },
      onPointerCancel: end,
    },
  };
}
