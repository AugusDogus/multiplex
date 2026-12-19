import {
  type FocusEvent,
  type ReactNode,
  type Ref,
  useEffect,
  useImperativeHandle,
  useRef,
  useState,
} from "react";
import type { PlaybackIntent } from "../../client/playback";
import { Arbiter, type ArbiterAction } from "../../client/syncplay/arbiter";
import { PlayerIcon } from "./PlayerIcon";
import { ReactionPicker, type ReactionName, SeatDots, type SeatView } from "./Room";
import { clock, SeekBar, VolumeSlider } from "./Scrubber";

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
  /** Metadata line under the title, e.g. `["1957", "96 min"]`; joined with the subtitle. */
  readonly meta?: readonly string[];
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

type Clock = {
  readonly current: number;
  readonly duration: number;
  readonly buffered: number;
  readonly paused: boolean;
};
type Volume = { readonly level: number; readonly muted: boolean };

/** Player behaviour, not styling: how long chrome lingers while playing, and the skip size. */
const Player = { chromeIdleMs: 3000, skipSeconds: 10 } as const;

function bufferedEnd(el: HTMLMediaElement) {
  const t = el.currentTime;
  for (let i = 0; i < el.buffered.length; i++)
    if (el.buffered.start(i) <= t && t <= el.buffered.end(i)) return el.buffered.end(i);
  return 0;
}

export function Transport(props: TransportProps) {
  const { intent, command, startAtSeconds } = props;
  const root = useRef<HTMLElement>(null);
  const media = useRef<HTMLVideoElement & HTMLAudioElement>(null);
  const [time, setTime] = useState<Clock>({ current: 0, duration: 0, buffered: 0, paused: true });
  const [volume, setVolume] = useState<Volume>({ level: 1, muted: false });
  const [scrub, setScrub] = useState<number | null>(null);
  const [failure, setFailure] = useState<string | null>(null);
  const [blocked, setBlocked] = useState(false);
  const [waiting, setWaiting] = useState(true);
  const [picker, setPicker] = useState(false);
  const [fullscreen, setFullscreen] = useState(false);
  /** Recent pointer or key activity; lapses after `Player.chromeIdleMs`. */
  const [awake, setAwake] = useState(true);
  /** Keyboard focus is inside the chrome, so it must stay on screen. */
  const [chromeFocus, setChromeFocus] = useState(false);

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

  const idle = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  function wake() {
    setAwake(true);
    clearTimeout(idle.current);
    idle.current = setTimeout(() => setAwake(false), Player.chromeIdleMs);
  }
  useEffect(() => {
    idle.current = setTimeout(() => setAwake(false), Player.chromeIdleMs);
    return () => clearTimeout(idle.current);
  }, []);

  useEffect(() => {
    const update = () => setFullscreen(document.fullscreenElement !== null);
    document.addEventListener("fullscreenchange", update);
    return () => document.removeEventListener("fullscreenchange", update);
  }, []);

  const sync = () => {
    const el = media.current;
    if (el)
      setTime({
        current: el.currentTime,
        duration: el.duration,
        buffered: bufferedEnd(el),
        paused: el.paused,
      });
  };
  const syncVolume = () => {
    const el = media.current;
    if (el) setVolume({ level: el.volume, muted: el.muted });
  };

  const live = intent.kind === "Hls" && intent.live;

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

  function seekTo(seconds: number) {
    setScrub(null);
    const el = media.current;
    if (!el || live || !Number.isFinite(el.duration)) return;
    const target = Math.min(el.duration, Math.max(0, seconds));
    el.currentTime = target;
    // Hold the fill at the target until the element reports it, so it never snaps back.
    setTime((t) => ({ ...t, current: target }));
    props.onSeek(target * 1000);
  }

  const skip = (seconds: number) => {
    const el = media.current;
    if (el) seekTo(el.currentTime + seconds);
  };

  function toggleMute() {
    const el = media.current;
    if (el) el.muted = !el.muted;
  }

  function changeVolume(level: number) {
    const el = media.current;
    if (!el) return;
    el.volume = level;
    el.muted = level === 0;
  }

  function toggleFullscreen() {
    const el = root.current;
    // Headless and embedded contexts may not offer fullscreen; the button is then a no-op.
    if (!el || !document.fullscreenEnabled) return;
    const request = document.fullscreenElement ? document.exitFullscreen() : el.requestFullscreen();
    // A refused request leaves the page as it was; resync the icon with reality.
    request.catch(() => setFullscreen(document.fullscreenElement !== null));
  }

  const onKey = useRef<(event: KeyboardEvent) => void>(() => {});
  onKey.current = (event) => {
    if (event.defaultPrevented || event.metaKey || event.ctrlKey || event.altKey) return;
    const target = event.target instanceof Element ? event.target : null;
    if (target?.closest("input, textarea, select, [contenteditable]")) return;
    wake();
    const onSlider = Boolean(target?.closest('[role="slider"]'));
    const onButton = Boolean(target?.closest("button"));
    switch (event.key) {
      case " ":
        // Space on a focused button activates that button instead.
        if (onButton || onSlider) return;
        togglePlay();
        break;
      case "k":
      case "K":
        togglePlay();
        break;
      case "ArrowLeft":
        if (onSlider) return;
        skip(-Player.skipSeconds);
        break;
      case "ArrowRight":
        if (onSlider) return;
        skip(Player.skipSeconds);
        break;
      case "m":
      case "M":
        toggleMute();
        break;
      case "f":
      case "F":
        toggleFullscreen();
        break;
      case "Escape":
        if (picker) setPicker(false);
        else if (props.chatOpen === true) return;
        else props.onClose();
        break;
      default:
        return;
    }
    event.preventDefault();
  };
  useEffect(() => {
    const listener = (event: KeyboardEvent) => onKey.current(event);
    window.addEventListener("keydown", listener);
    return () => window.removeEventListener("keydown", listener);
  }, []);

  const video = intent.kind !== "Image" && intent.media === "video";
  // Only video hides its chrome: photos and music have nothing behind it to reveal.
  const chromeShown =
    !video ||
    time.paused ||
    scrub !== null ||
    picker ||
    props.chatOpen === true ||
    awake ||
    chromeFocus ||
    blocked ||
    failure !== null;

  /** A touch tap on hidden chrome reveals it rather than toggling playback. */
  const tapRevealed = useRef(false);
  const chromeFocusEvents = {
    onFocus: (event: FocusEvent<HTMLElement>) =>
      setChromeFocus(event.target.matches(":focus-visible")),
    onBlur: (event: FocusEvent<HTMLElement>) => {
      if (!event.currentTarget.contains(event.relatedTarget)) setChromeFocus(false);
    },
  };

  const metaLine = [...(props.meta ?? []), ...(props.subtitle ? [props.subtitle] : [])].join(" · ");
  const mediaEvents = {
    onLoadedMetadata: () => {
      apply(latest.current);
      sync();
      syncVolume();
    },
    onTimeUpdate: sync,
    onDurationChange: sync,
    onProgress: sync,
    onPlay: sync,
    onPause: sync,
    onVolumeChange: syncVolume,
    onLoadStart: () => setWaiting(true),
    onWaiting: () => setWaiting(true),
    onCanPlay: () => setWaiting(false),
    onSeeked: () => setWaiting(false),
    onPlaying: () => {
      setWaiting(false);
      sync();
    },
    onError: () => {
      setWaiting(false);
      setFailure("The browser could not decode this media. Try another item or browser.");
    },
  };

  return (
    <section
      ref={root}
      className="mpx-transport"
      data-media={intent.kind === "Image" ? "photo" : intent.media}
      data-chrome={chromeShown ? "shown" : "hidden"}
      data-chat={props.chatOpen === true ? "open" : "closed"}
      aria-label={`Now playing: ${props.title}`}
      onPointerDown={(event) => {
        tapRevealed.current = event.pointerType === "touch" && !chromeShown;
        wake();
      }}
      onPointerMove={(event) => {
        if (event.pointerType !== "touch") wake();
      }}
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
          <video
            ref={media}
            playsInline
            onClick={() => {
              if (!tapRevealed.current) togglePlay();
            }}
            {...mediaEvents}
          />
        )}
        {props.children}
      </div>
      {intent.kind === "Image" ? null : (
        <span
          className="mpx-transport__spinner"
          data-visible={waiting && failure === null && !blocked}
          aria-hidden="true"
        />
      )}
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
      <header className="mpx-transport__chrome" data-edge="top" {...chromeFocusEvents}>
        <div className="mpx-transport__heading">
          <h2 className="mpx-transport__title">{props.title}</h2>
          {metaLine ? <p className="mpx-transport__meta">{metaLine}</p> : null}
        </div>
        <button
          type="button"
          className="mpx-icon-button"
          aria-label="Close"
          onClick={props.onClose}
        >
          <PlayerIcon name="close" />
        </button>
      </header>
      {intent.kind === "Image" ? null : (
        <div className="mpx-transport__chrome" data-edge="bottom" {...chromeFocusEvents}>
          {failure ? (
            <p className="mpx-transport__error" role="alert">
              {failure}
            </p>
          ) : null}
          {live ? (
            <div className="mpx-transport__progress">
              <span className="mpx-live-badge">
                <span className="mpx-live-dot" aria-hidden="true" />
                Live
              </span>
              <span className="mpx-transport__time">{clock(time.current)}</span>
            </div>
          ) : (
            <SeekBar
              current={scrub ?? time.current}
              duration={time.duration}
              buffered={time.buffered}
              onScrub={setScrub}
              onCommit={seekTo}
            />
          )}
          <div className="mpx-transport__controls">
            <div className="mpx-transport__side" data-side="start">
              {props.seats && props.seats.length > 0 ? <SeatDots seats={props.seats} /> : null}
              {props.drift.kind !== "Solo" ? (
                <span className="mpx-drift" data-state={props.drift.kind} role="status">
                  {DriftStatus.label(props.drift)}
                </span>
              ) : null}
            </div>
            <div className="mpx-transport__center">
              <button
                type="button"
                className="mpx-icon-button"
                aria-label={`Skip back ${Player.skipSeconds} seconds`}
                disabled={live}
                onClick={() => skip(-Player.skipSeconds)}
              >
                <PlayerIcon name="skipBack" />
              </button>
              <button
                type="button"
                className="mpx-icon-button"
                data-size="large"
                aria-label={time.paused ? "Play" : "Pause"}
                onClick={togglePlay}
              >
                <PlayerIcon name={time.paused ? "play" : "pause"} />
              </button>
              <button
                type="button"
                className="mpx-icon-button"
                aria-label={`Skip forward ${Player.skipSeconds} seconds`}
                disabled={live}
                onClick={() => skip(Player.skipSeconds)}
              >
                <PlayerIcon name="skipForward" />
              </button>
            </div>
            <div className="mpx-transport__side" data-side="end">
              <div className="mpx-transport__volume">
                <button
                  type="button"
                  className="mpx-icon-button"
                  aria-label={volume.muted ? "Unmute" : "Mute"}
                  onClick={toggleMute}
                >
                  <PlayerIcon
                    name={volume.muted || volume.level === 0 ? "volumeOff" : "volume"}
                    small
                  />
                </button>
                <VolumeSlider level={volume.level} muted={volume.muted} onChange={changeVolume} />
              </div>
              {props.onReact ? (
                <div className="mpx-transport__react">
                  <button
                    type="button"
                    className="mpx-icon-button"
                    aria-expanded={picker}
                    aria-label="Reactions"
                    onClick={() => setPicker((open) => !open)}
                  >
                    <PlayerIcon name="smile" small />
                  </button>
                  {picker ? (
                    <ReactionPicker
                      onReact={(emoji) => {
                        props.onReact?.(emoji);
                        setPicker(false);
                      }}
                    />
                  ) : null}
                </div>
              ) : null}
              {props.onToggleChat ? (
                <button
                  type="button"
                  className="mpx-icon-button"
                  aria-pressed={props.chatOpen === true}
                  aria-label="Chat"
                  onClick={props.onToggleChat}
                >
                  <PlayerIcon name="chat" small />
                </button>
              ) : null}
              <button
                type="button"
                className="mpx-icon-button"
                aria-label={fullscreen ? "Exit fullscreen" : "Fullscreen"}
                onClick={toggleFullscreen}
              >
                <PlayerIcon name={fullscreen ? "minimize" : "maximize"} small />
              </button>
            </div>
          </div>
        </div>
      )}
    </section>
  );
}
