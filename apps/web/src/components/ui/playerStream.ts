/** Attaching a stream to the player's media element, and what happens when it breaks. */
import { type RefObject, useEffect, useRef, useState } from "react";
import { Farewells } from "../../client/farewells";
import type { PlaybackIntent } from "../../client/playback";
import type { Problem } from "../../client/problem";
import { HiddenAnswer, jumpingLoader } from "./streamJump";
import type { StreamLoss } from "./streamLoss";

/** Nearer than this to a live stream's end, it would run dry. */
const liveSlackSeconds = 1;

/** The part of a media element a freshly attached stream starts on. */
type Startable = { currentTime: number; readonly play: () => Promise<void> };

/**
 * - `Playing`: `play()` started playback.
 * - `Blocked`: the browser refused `play()` (autoplay policy); the viewer must press play.
 * - `Paused`: autoplay was off, so the stream stays paused at its start point.
 */
type StreamStartOutcome = "Playing" | "Blocked" | "Paused";

export const StreamStart = {
  /**
   * Seeks a freshly loaded stream to `atSeconds` (when given) and plays it only when `autoplay`
   * holds. A re-plan of paused playback passes `autoplay: false`, so the replacement stream
   * loads at the same spot and stays paused instead of resuming on its own.
   */
  begin: (
    el: Startable,
    start: { readonly atSeconds?: number; readonly autoplay: boolean },
  ): Promise<StreamStartOutcome> => {
    if (start.atSeconds !== undefined) el.currentTime = start.atSeconds;
    if (!start.autoplay) return Promise.resolve("Paused");
    return el.play().then(
      () => "Playing" as const,
      () => "Blocked" as const,
    );
  },
} as const;

/** The newest moment that hls.js can play of a live stream. */
type LiveEdge = { readonly atSeconds: number; readonly segmentSeconds: number };

export function useStream(
  media: RefObject<HTMLMediaElement | null>,
  {
    intent,
    startAtSeconds,
    autoplay,
  }: {
    readonly intent: PlaybackIntent | undefined;
    readonly startAtSeconds: number;
    readonly autoplay: boolean;
  },
  options: {
    /** Whether a room decides what plays, once metadata loads. */
    readonly isLed: () => boolean;
    /** Whether the viewer paused while there was nothing to pause. */
    readonly isHeld: () => boolean;
    /** The stream broke off. Returns whether something is done about it. */
    readonly onLost: ((loss: StreamLoss) => boolean) | undefined;
    /** The server has sent something that plays. */
    readonly onFlows: (() => void) | undefined;
  },
) {
  const latest = useRef(options);
  latest.current = options;
  const [failure, setFailure] = useState<Problem | null>(null);
  /** Whether the browser waits for a press before it plays. */
  const [blocked, setBlocked] = useState(false);
  /** Browsers that play HLS themselves do not say how near live they can get. */
  const liveEdge = useRef<(() => LiveEdge | undefined) | undefined>(undefined);
  /** Only hls.js can stop to ask for more and start again. */
  const loading = useRef<Pick<StreamLoss, "rest" | "carryOn" | "renew">>({});

  useEffect(() => {
    const el = media.current;
    if (!el || intent === undefined) return;
    setFailure(null);
    /** Another stream has taken its place, or the player is closed. */
    let isOver = false;
    // A room command, when present, decides play state once metadata loads (`apply`).
    const begin = (atSeconds: number | undefined) =>
      StreamStart.begin(el, {
        ...(atSeconds === undefined ? {} : { atSeconds }),
        autoplay: autoplay && !latest.current.isLed() && !latest.current.isHeld(),
      }).then((outcome) => {
        // A stream that is replaced before it plays breaks off its start, and the browser no rule.
        if (outcome !== "Paused" && !isOver) setBlocked(outcome === "Blocked");
      });
    if (intent.kind === "Hls" && intent.engine === "hls.js") {
      let engine: { readonly destroy: () => void } | undefined;
      import("hls.js").then(
        ({ default: Hls }) => {
          if (isOver) return;
          const renewal = { isDue: false };
          const isRenewable = intent.session !== undefined && !intent.live;
          const hls = new Hls({
            startPosition: intent.live ? -1 : startAtSeconds,
            lowLatencyMode: intent.live,
            // Makes `seekable` start where the server's playlist does, not at 0.
            liveDurationInfinity: true,
            // Only what the server makes for this player can be opened anew elsewhere.
            ...(isRenewable
              ? {
                  fLoader: jumpingLoader(Hls.DefaultConfig.loader, {
                    url: intent.url,
                    startSeconds: intent.startSeconds,
                    wantedSeconds: () => el.currentTime,
                    renewal,
                  }),
                }
              : {}),
          });
          let nearest = Number.POSITIVE_INFINITY;
          liveEdge.current = () => {
            const { seekable, currentTime, paused, readyState } = el;
            if (seekable.length === 0) return undefined;
            const end = seekable.end(seekable.length - 1);
            if (!paused && readyState === HTMLMediaElement.HAVE_ENOUGH_DATA)
              nearest = Math.min(nearest, Math.max(liveSlackSeconds, end - currentTime));
            return {
              // hls.js holds back further than a stream may well be playing already.
              atSeconds: Math.max(hls.liveSyncPosition ?? 0, end - nearest),
              segmentSeconds: hls.latestLevelDetails?.targetduration ?? 0,
            };
          };
          const carryOn = () => {
            // Without a parsed manifest there is nothing for `startLoad` to resume.
            if (hls.levels.length === 0) hls.loadSource(intent.url);
            else hls.startLoad();
          };
          const renew = () => {
            renewal.isDue = true;
            hls.startLoad();
          };
          if (!intent.live)
            loading.current = {
              rest: () => hls.stopLoad(),
              carryOn,
              ...(isRenewable ? { renew } : {}),
            };
          // Recover once per kind from fatal network/media errors before giving up.
          const recovered = { network: false, media: false };
          hls.on(Hls.Events.ERROR, (_event, data) => {
            const problem = {
              text: "Playback stopped because the server no longer answers, or cannot play this.",
              details: `${data.type}: ${data.details}`,
            };
            // hls.js asks a server that is gone for a minute, and then never again. What is loaded
            // still plays by then. A 404 it repeats too, but a dropped session never comes back.
            if (!intent.live && data.type === Hls.ErrorTypes.NETWORK_ERROR) {
              const isTaken = latest.current.onLost?.({
                kind:
                  data.response?.code === 404
                    ? "Dropped"
                    : data.response?.text === HiddenAnswer.text
                      ? "Refused"
                      : "Unanswered",
                isFatal: data.fatal,
                problem,
                ...loading.current,
              });
              if (data.fatal && isTaken !== true) setFailure(problem);
              return;
            }
            if (!data.fatal) return;
            if (data.type === Hls.ErrorTypes.NETWORK_ERROR && !recovered.network) {
              recovered.network = true;
              return carryOn();
            }
            if (data.type === Hls.ErrorTypes.MEDIA_ERROR && !recovered.media) {
              recovered.media = true;
              hls.recoverMediaError();
              return;
            }
            if (intent.live && latest.current.onLost?.({ kind: "Dropped", isFatal: true, problem }))
              return;
            setFailure(problem);
          });
          hls.on(Hls.Events.FRAG_LOADED, (_event, { frag }) => {
            if (frag.sn !== "initSegment") latest.current.onFlows?.();
            recovered.network = false;
            recovered.media = false;
          });
          hls.on(Hls.Events.MANIFEST_PARSED, () => {
            // `startPosition` already seeks.
            void begin(undefined);
          });
          hls.loadSource(intent.url);
          hls.attachMedia(el);
          engine = hls;
        },
        (cause: unknown) =>
          setFailure({
            text: "The player did not load. Check your connection, then reload this page.",
            details: `hls.js: ${String(cause)}`,
          }),
      );
      return () => {
        isOver = true;
        liveEdge.current = undefined;
        loading.current = {};
        engine?.destroy();
      };
    }
    const live = intent.kind === "Hls" && intent.live;
    const start = () => {
      void begin(startAtSeconds > 0 && !live ? startAtSeconds : undefined);
    };
    const open = () => {
      if (!isOver) el.src = intent.url;
    };
    const farewells = intent.kind === "Direct" ? Farewells.settled() : undefined;
    if (farewells === undefined) open();
    else void farewells.then(open);
    el.addEventListener("loadedmetadata", start, { once: true });
    const flows = () => latest.current.onFlows?.();
    el.addEventListener("canplay", flows);
    return () => {
      isOver = true;
      el.removeEventListener("loadedmetadata", start);
      el.removeEventListener("canplay", flows);
      el.removeAttribute("src");
      el.load();
    };
  }, [intent, startAtSeconds, autoplay]);

  return { failure, setFailure, blocked, setBlocked, liveEdge, loading };
}
