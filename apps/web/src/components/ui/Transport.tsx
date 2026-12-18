import { type ReactNode, type Ref, useEffect, useImperativeHandle, useRef, useState } from "react";
import type { PlaybackIntent } from "../../client/playback";
import { Arbiter, type ArbiterAction } from "../../client/syncplay/arbiter";
import { ReactionPicker, type ReactionName, SeatDots, type SeatView } from "./Room";

export type DriftStatus =
  | { readonly kind: "Solo" }
  | { readonly kind: "InSync" }
  | { readonly kind: "Nudging"; readonly driftMs: number }
  | { readonly kind: "Seeking"; readonly driftMs: number };

export const DriftStatus = {
  fromAction: (action: ArbiterAction): DriftStatus => {
    switch (action.kind) {
      case "soft_nudge":
        return { kind: "Nudging", driftMs: action.driftMs };
      case "hard_seek":
        return { kind: "Seeking", driftMs: action.driftMs };
      default:
        return { kind: "InSync" };
    }
  },
  label: (status: DriftStatus) => {
    switch (status.kind) {
      case "Solo":
        return "";
      case "InSync":
        return "In sync";
      case "Nudging":
        return `Catching up ${Math.round(Math.abs(status.driftMs))}ms`;
      case "Seeking":
        return `Resyncing ${(Math.abs(status.driftMs) / 1000).toFixed(1)}s`;
    }
  },
} as const;

/** A directive from the room: where playback should be and how to get there. */
export type SyncCommand = {
  readonly seq: number;
  readonly paused: boolean;
  readonly action: ArbiterAction;
};

/** Measured player position for drift correction, exposed to the Watch Together layer. */
export type TransportHandle = { readonly positionMs: () => number | undefined };

export type TransportProps = {
  readonly intent: PlaybackIntent;
  readonly title: string;
  readonly subtitle?: string;
  readonly artworkUrl?: string;
  /** Resume point in seconds; HLS timelines start at zero so this is a seek, not a URL offset. */
  readonly startAtSeconds: number;
  readonly command?: SyncCommand;
  readonly drift: DriftStatus;
  readonly seats?: readonly SeatView[];
  readonly chatOpen?: boolean;
  readonly onSeek: (positionMs: number) => void;
  readonly onPlayPause: (paused: boolean, positionMs: number) => void;
  readonly onReact?: (emoji: ReactionName) => void;
  readonly onToggleChat?: () => void;
  readonly onClose: () => void;
  readonly handle?: Ref<TransportHandle>;
  /** Room overlay (chat drawer, reaction bursts). */
  readonly children?: ReactNode;
};

function clock(seconds: number) {
  if (!Number.isFinite(seconds)) return "0:00";
  const s = Math.max(0, Math.floor(seconds));
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const ss = String(s % 60).padStart(2, "0");
  return h > 0 ? `${h}:${String(m).padStart(2, "0")}:${ss}` : `${m}:${ss}`;
}

type Clock = { readonly current: number; readonly duration: number; readonly paused: boolean };

export function Transport(props: TransportProps) {
  const { intent, command, startAtSeconds } = props;
  const media = useRef<HTMLVideoElement & HTMLAudioElement>(null);
  const [time, setTime] = useState<Clock>({ current: 0, duration: 0, paused: true });
  const [scrub, setScrub] = useState<number | null>(null);
  const [failure, setFailure] = useState<string | null>(null);
  const [blocked, setBlocked] = useState(false);
  const [picker, setPicker] = useState(false);

  useImperativeHandle(props.handle, () => ({
    positionMs: () => (media.current ? media.current.currentTime * 1000 : undefined),
  }));

  useEffect(() => {
    const el = media.current;
    if (!el || intent.kind === "Image") return;
    setFailure(null);
    if (intent.kind === "Hls" && intent.engine === "hls.js") {
      let cancelled = false;
      let engine: { readonly destroy: () => void } | undefined;
      import("hls.js").then(
        ({ default: Hls }) => {
          if (cancelled) return;
          const hls = new Hls({
            startPosition: intent.live ? -1 : startAtSeconds,
            lowLatencyMode: intent.live,
          });
          // Recover once per kind from fatal network/media errors before giving up.
          const recovered = { network: false, media: false };
          hls.on(Hls.Events.ERROR, (_event, data) => {
            if (!data.fatal) return;
            if (data.type === Hls.ErrorTypes.NETWORK_ERROR && !recovered.network) {
              recovered.network = true;
              hls.startLoad();
              return;
            }
            if (data.type === Hls.ErrorTypes.MEDIA_ERROR && !recovered.media) {
              recovered.media = true;
              hls.recoverMediaError();
              return;
            }
            setFailure(
              `Playback stopped (${data.type}: ${data.details}). The stream may have ended or the server is unreachable; close and retry.`,
            );
          });
          hls.on(Hls.Events.FRAG_LOADED, () => {
            recovered.network = false;
            recovered.media = false;
          });
          hls.on(Hls.Events.MANIFEST_PARSED, () => {
            if (!latest.current)
              el.play().then(
                () => setBlocked(false),
                () => setBlocked(true),
              );
          });
          hls.loadSource(intent.url);
          hls.attachMedia(el);
          engine = hls;
        },
        (cause: unknown) =>
          setFailure(`Could not load the HLS engine: ${String(cause)}. Reload the page and retry.`),
      );
      return () => {
        cancelled = true;
        engine?.destroy();
      };
    }
    const live = intent.kind === "Hls" && intent.live;
    const start = () => {
      if (startAtSeconds > 0 && !live) el.currentTime = startAtSeconds;
      if (!latest.current)
        el.play().then(
          () => setBlocked(false),
          () => setBlocked(true),
        );
    };
    el.src = intent.url;
    el.addEventListener("loadedmetadata", start, { once: true });
    return () => {
      el.removeEventListener("loadedmetadata", start);
      el.removeAttribute("src");
      el.load();
    };
  }, [intent, startAtSeconds]);

  const latest = useRef(command);
  latest.current = command;
  const nudgeReset = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  useEffect(() => () => clearTimeout(nudgeReset.current), []);
  const apply = (target: SyncCommand | undefined) => {
    const el = media.current;
    // Before metadata loads, seeks and play() are lost; onLoadedMetadata re-applies.
    if (!el || !target || el.readyState < HTMLMediaElement.HAVE_METADATA) return;
    const { action } = target;
    if (action.kind === "hard_seek") el.currentTime = action.positionMs / 1000;
    clearTimeout(nudgeReset.current);
    el.playbackRate = action.kind === "soft_nudge" ? action.rate : 1;
    // A nudge closes its drift in bounded time; then return to 1.0x rather than overshooting.
    if (action.kind === "soft_nudge")
      nudgeReset.current = setTimeout(() => {
        el.playbackRate = 1;
      }, Arbiter.nudgeDurationMs(action));
    if (target.paused && !el.paused) el.pause();
    if (!target.paused && el.paused)
      el.play().then(
        () => setBlocked(false),
        () => setBlocked(true),
      );
  };
  useEffect(() => apply(command), [command]);

  const sync = () => {
    const el = media.current;
    if (el) setTime({ current: el.currentTime, duration: el.duration, paused: el.paused });
  };

  function togglePlay() {
    const el = media.current;
    if (!el) return;
    const paused = !el.paused;
    if (paused) el.pause();
    else
      el.play().then(
        () => setBlocked(false),
        () => setBlocked(true),
      );
    props.onPlayPause(paused, el.currentTime * 1000);
  }

  function commit() {
    const el = media.current;
    if (!el || scrub === null) return;
    el.currentTime = scrub;
    props.onSeek(scrub * 1000);
    setScrub(null);
  }

  const live = intent.kind === "Hls" && intent.live;
  const shown = scrub ?? time.current;
  const mediaEvents = {
    onLoadedMetadata: () => apply(latest.current),
    onTimeUpdate: sync,
    onDurationChange: sync,
    onPlay: sync,
    onPause: sync,
    onError: () =>
      setFailure("The browser could not decode this media. Try another item or browser."),
  };

  return (
    <section
      className="mpx-transport"
      data-media={intent.kind === "Image" ? "photo" : intent.media}
      aria-label={`Now playing: ${props.title}`}
    >
      <div className="mpx-transport__stage">
        {intent.kind === "Image" ? (
          <img className="mpx-transport__photo" src={intent.url} alt={props.title} />
        ) : intent.media === "audio" ? (
          <>
            {props.artworkUrl ? (
              <img className="mpx-transport__artwork" src={props.artworkUrl} alt="" />
            ) : null}
            <audio ref={media} {...mediaEvents} />
          </>
        ) : (
          <video ref={media} playsInline {...mediaEvents} />
        )}
        {props.children}
      </div>
      {failure ? (
        <p className="mpx-transport__error" role="alert">
          {failure}
        </p>
      ) : null}
      {blocked ? (
        <button
          type="button"
          className="mpx-button mpx-transport__unblock"
          data-variant="primary"
          onClick={togglePlay}
        >
          Tap to play
        </button>
      ) : null}
      <div className="mpx-transport__bar">
        <div className="mpx-transport__heading">
          <div>
            <p className="mpx-transport__title">{props.title}</p>
            {props.subtitle ? <p className="mpx-transport__subtitle">{props.subtitle}</p> : null}
          </div>
          {live ? (
            <span className="mpx-live-badge">
              <span className="mpx-live-dot" aria-hidden="true" />
              Live
            </span>
          ) : null}
          {props.drift.kind !== "Solo" ? (
            <span className="mpx-drift" data-state={props.drift.kind} role="status">
              {DriftStatus.label(props.drift)}
            </span>
          ) : null}
          {props.seats && props.seats.length > 0 ? <SeatDots seats={props.seats} /> : null}
        </div>
        {intent.kind === "Image" ? null : (
          <div className="mpx-transport__controls">
            <button
              type="button"
              className="mpx-icon-button"
              data-size="large"
              onClick={togglePlay}
              aria-label={time.paused ? "Play" : "Pause"}
            >
              {time.paused ? "▶" : "❚❚"}
            </button>
            {live ? (
              <span className="mpx-transport__time">{clock(time.current)}</span>
            ) : (
              <>
                <span className="mpx-transport__time">{clock(shown)}</span>
                <input
                  className="mpx-scrubber"
                  type="range"
                  min={0}
                  max={Number.isFinite(time.duration) ? time.duration : 0}
                  step={0.1}
                  value={shown}
                  aria-label="Seek"
                  aria-valuetext={clock(shown)}
                  onChange={(e) => setScrub(Number(e.target.value))}
                  onPointerUp={commit}
                  onKeyUp={commit}
                />
                <span className="mpx-transport__time">{clock(time.duration)}</span>
              </>
            )}
          </div>
        )}
        <div className="mpx-transport__actions">
          {props.onReact ? (
            <>
              <button
                type="button"
                className="mpx-icon-button"
                aria-expanded={picker}
                aria-label="Reactions"
                onClick={() => setPicker((open) => !open)}
              >
                🍿
              </button>
              {picker ? (
                <ReactionPicker
                  onReact={(emoji) => {
                    props.onReact?.(emoji);
                    setPicker(false);
                  }}
                />
              ) : null}
            </>
          ) : null}
          {props.onToggleChat ? (
            <button
              type="button"
              className="mpx-icon-button"
              aria-pressed={props.chatOpen === true}
              aria-label="Chat"
              onClick={props.onToggleChat}
            >
              💬
            </button>
          ) : null}
          <button type="button" className="mpx-button" data-variant="ghost" onClick={props.onClose}>
            Close
          </button>
        </div>
      </div>
    </section>
  );
}
