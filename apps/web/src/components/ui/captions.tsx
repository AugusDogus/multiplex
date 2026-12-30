/** Subtitles over the picture, which make room for the controls. */
import { useCallback, useEffect, useRef, useState } from "react";
import { cn } from "~/lib/utils";
import { CaptionSize } from "./captionSize";

/** A client-rendered WebVTT subtitle (zero transcode), read by the video's own `<track>`. */
export type TextTrackSource = {
  readonly url: string;
  readonly label: string;
  readonly language?: string;
  /** The file has styles of its own, which only the browser can draw. */
  readonly isStyled?: boolean;
};

/** Where the browser draws its own lines while the controls show, in percent from the top. */
const raisedLine = 72;

type Placement = Pick<VTTCue, "line" | "position" | "align" | "size" | "vertical" | "region">;

/** Whether a cue sits at the bottom, where the controls come. */
const isLoose = (cue: Pick<Placement, "line" | "vertical" | "region">) =>
  cue.line === "auto" && cue.vertical === "" && (cue.region ?? null) === null;

export const Captions = {
  /**
   * Which cues of a file Multiplex draws: the ones at the bottom. The browser draws those that the
   * file puts somewhere else, and all of them when some at the bottom are moved to a side, since
   * the two would cover each other.
   */
  drawn: <C extends Placement>(cues: readonly C[]): readonly C[] => {
    const loose = cues.filter(isLoose);
    const isMoved = (cue: C) =>
      cue.position !== "auto" || cue.align !== "center" || cue.size !== 100;
    return loose.some(isMoved) ? [] : loose;
  },
} as const;

const cuesOf = (list: TextTrackCueList | null) =>
  Array.from(list ?? []).filter((cue) => cue instanceof VTTCue);

/**
 * The file is read twice: from `drawn` come the lines that Multiplex draws, and `native` keeps the
 * others, which the browser draws.
 */
export function useCaptions(source: TextTrackSource | undefined, isRaised: boolean) {
  const drawn = useRef<HTMLTrackElement>(null);
  const native = useRef<HTMLTrackElement>(null);
  const [lines, setLines] = useState<readonly VTTCue[]>([]);
  /** The browser's own cues that sit at the bottom. */
  const loose = useRef<readonly VTTCue[]>([]);
  const raised = useRef(isRaised);
  raised.current = isRaised;
  const url = source?.url;
  const isStyled = source?.isStyled === true;

  const place = useCallback(() => {
    for (const cue of loose.current) {
      cue.snapToLines = !raised.current;
      cue.line = raised.current ? raisedLine : "auto";
    }
  }, []);
  useEffect(place, [place, isRaised]);

  useEffect(() => {
    const ours = drawn.current;
    const theirs = native.current;
    if (url === undefined || ours === null || theirs === null) return;
    /** Empty until the file is there. */
    let mine: ReadonlySet<VTTCue> = new Set();
    const show = () => setLines(cuesOf(ours.track.activeCues).filter((cue) => mine.has(cue)));
    const sort = () => {
      if (!isStyled) mine = new Set(Captions.drawn(cuesOf(ours.track.cues)));
      show();
    };
    const sortTheirs = () => {
      const { track } = theirs;
      if (!isStyled) for (const cue of Captions.drawn(cuesOf(track.cues))) track.removeCue(cue);
      const left = cuesOf(track.cues);
      loose.current = left.filter(isLoose);
      place();
      track.mode = left.length > 0 ? "showing" : "disabled";
    };
    ours.addEventListener("load", sort);
    ours.track.addEventListener("cuechange", show);
    theirs.addEventListener("load", sortTheirs);
    // Read, but not shown by the browser before it is sorted.
    ours.track.mode = "hidden";
    theirs.track.mode = "hidden";
    return () => {
      ours.removeEventListener("load", sort);
      ours.track.removeEventListener("cuechange", show);
      theirs.removeEventListener("load", sortTheirs);
      loose.current = [];
      setLines([]);
    };
  }, [url, isStyled, place]);

  return { drawn, native, lines };
}

/** The two `<track>` elements of `useCaptions`, for inside the video. */
export function CaptionTracks(props: {
  readonly source: TextTrackSource | undefined;
  readonly captions: Pick<ReturnType<typeof useCaptions>, "drawn" | "native">;
}) {
  const { source, captions } = props;
  if (source === undefined) return null;
  const track = {
    kind: "subtitles",
    src: source.url,
    label: source.label,
    ...(source.language ? { srcLang: source.language } : {}),
  };
  return (
    <>
      <track key={`drawn ${source.url}`} ref={captions.drawn} {...track} />
      <track key={`native ${source.url}`} ref={captions.native} {...track} />
    </>
  );
}

export function CaptionLines(props: {
  readonly lines: readonly VTTCue[];
  readonly size: CaptionSize;
  readonly place: "Bottom" | "AboveControls" | "AbovePhoneControls";
}) {
  const { lines, place } = props;
  if (lines.length === 0) return null;
  return (
    <div
      className={cn(
        "pointer-events-none absolute inset-x-0 z-10 flex justify-center px-6 transition-[bottom] duration-300 motion-reduce:transition-none",
        place === "Bottom" ? "bottom-8" : place === "AboveControls" ? "bottom-28" : "bottom-20",
      )}
      role="region"
      aria-label="Subtitles"
      aria-live="polite"
    >
      <div className="flex max-w-[85%] flex-col items-center gap-1 text-center">
        {lines.map((cue) => (
          <Line key={`${cue.startTime} ${cue.text}`} cue={cue} size={props.size} />
        ))}
      </div>
    </div>
  );
}

function Line({ cue, size }: { readonly cue: VTTCue; readonly size: CaptionSize }) {
  // The browser has read the file, so its italics and entities come out as they should.
  const words = useCallback(
    (line: HTMLParagraphElement | null) => line?.replaceChildren(cue.getCueAsHTML()),
    [cue],
  );
  return (
    <p
      ref={words}
      className={cn(
        "rounded-sm bg-black/75 leading-snug font-medium tracking-wide whitespace-pre-line text-white text-shadow-sm",
        CaptionSize.line(size),
      )}
    />
  );
}
