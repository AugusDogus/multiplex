import {
  type CSSProperties,
  type FocusEvent,
  type ReactNode,
  type SyntheticEvent,
  type Ref,
  useEffect,
  useImperativeHandle,
  useRef,
  useState,
} from "react";
import type { PlaybackIntent } from "../../client/playback";
import { Arbiter, type ArbiterAction } from "../../client/syncplay/arbiter";
import { BufferReadiness, type MediaActivity } from "../../client/syncplay/readiness";
import { Img } from "./Img";
import { PlayerIcon } from "./PlayerIcon";
import { PlayerSettings, type SettingsGroup } from "./PlayerSettings";
import { SeatDots, type SeatView } from "./Room";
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

/** What the media element reports, for progress tracking. Times are milliseconds. */
export type PlaybackSample = {
  readonly kind: "Tick" | "Seeked";
  readonly paused: boolean;
  readonly positionMs: number;
  readonly durationMs: number;
};

/** A floating "Skip Intro" style button shown while the playhead is inside a span. */
export type SkipPrompt = {
  readonly label: string;
  readonly startMs: number;
  readonly endMs: number;
};

/** The next item card, shown in the last stretch of playback or once credits begin. */
export type UpNextPrompt = {
  readonly title: string;
  readonly detail?: string;
  /** Show the card from here (for example the credits marker) instead of only near the end. */
  readonly fromMs?: number;
  /**
   * Solo playback only: count down this many seconds once credits begin (or the media ends),
   * then play. Dismiss cancels; Watch Together never autoplays.
   */
  readonly autoplaySeconds?: number;
  readonly onPlay: () => void;
};

export const UpNext = {
  leadSeconds: 30,
  autoplaySeconds: 10,
  /** In the last `leadSeconds` of a known duration, or once `fromMs` (credits) is reached. */
  visible: (prompt: UpNextPrompt, currentSeconds: number, durationSeconds: number) =>
    Number.isFinite(durationSeconds) &&
    durationSeconds > 0 &&
    (durationSeconds - currentSeconds <= UpNext.leadSeconds ||
      (prompt.fromMs !== undefined && currentSeconds * 1000 >= prompt.fromMs)),
  /**
   * Whether the autoplay countdown runs: only for prompts that autoplay, and only once the
   * credits marker is reached or the media has ended, so no episode is cut short.
   */
  countdownDue: (prompt: UpNextPrompt, currentSeconds: number, ended: boolean) =>
    prompt.autoplaySeconds !== undefined &&
    (ended || (prompt.fromMs !== undefined && currentSeconds * 1000 >= prompt.fromMs)),
} as const;

/** A client-rendered WebVTT subtitle (zero transcode), shown as the video's native `<track>`. */
export type TextTrackSource = {
  readonly url: string;
  readonly label: string;
  readonly language?: string;
};

/**
 * Hide the page scrollbar while the full-bleed player is up; returns the release that restores
 * whatever overflow the page had before.
 */
export const ScrollLock = {
  hold: (style: { overflow: string }) => {
    const previous = style.overflow;
    style.overflow = "hidden";
    return () => {
      style.overflow = previous;
    };
  },
} as const;

/** Measured player position for drift correction, exposed to the Watch Together layer. */
export type TransportHandle = {
  readonly positionMs: () => number | undefined;
  /** Whether media is playing now (not paused or ended); unset before the element mounts. */
  readonly playing: () => boolean | undefined;
};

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

export type TransportProps = {
  readonly intent: PlaybackIntent;
  readonly title: string;
  /** Metadata line under the title, e.g. `["1957", "96 min"]`; joined with the subtitle. */
  readonly meta?: readonly string[];
  readonly subtitle?: string;
  readonly artworkUrl?: string;
  /** Resume point in seconds; HLS timelines start at zero so this is a seek, not a URL offset. */
  readonly startAtSeconds: number;
  /**
   * Whether a newly loaded stream starts playing. False when a re-plan replaces a paused stream,
   * so it stays paused at `startAtSeconds`. A room `command` decides play state instead.
   */
  readonly autoplay: boolean;
  readonly command?: SyncCommand;
  readonly drift: DriftStatus;
  readonly seats?: readonly SeatView[];
  readonly onSeek: (positionMs: number) => void;
  readonly onPlayPause: (paused: boolean, positionMs: number) => void;
  readonly onClose: () => void;
  readonly handle?: Ref<TransportHandle>;
  /** Track pickers (audio, subtitles, quality). Speed is added for solo VOD playback. */
  readonly settings?: readonly SettingsGroup[];
  readonly skips?: readonly SkipPrompt[];
  readonly upNext?: UpNextPrompt;
  /** Client-rendered subtitles for video, attached as a native `<track>`. */
  readonly textTrack?: TextTrackSource;
  readonly onSample?: (sample: PlaybackSample) => void;
  /**
   * Whether the media can play smoothly now, re-read on every buffer and network event (repeats
   * included). Watch Together publishes it as SyncPlay `Set.ready`.
   */
  readonly onReadiness?: (ready: boolean) => void;
  /** Overlay on the stage, such as a room notice. */
  readonly children?: ReactNode;
};

type Clock = {
  readonly current: number;
  readonly duration: number;
  readonly buffered: number;
  readonly paused: boolean;
};
type Volume = { readonly level: number; readonly muted: boolean };
/** Fraction of the Up Next countdown still to run, for its draining meter. */
type MeterVars = CSSProperties & Record<"--left", number>;
const meter = (fraction: number): MeterVars => ({ "--left": fraction });

/** Player behaviour, not styling: how long chrome lingers while playing, and the skip size. */
const Player = {
  chromeIdleMs: 3000,
  skipSeconds: 10,
  rates: [0.5, 0.75, 1, 1.25, 1.5, 2],
  /** Up Next countdown refresh; well under a second so the shown number never lags. */
  countdownTickMs: 250,
} as const;

/**
 * Subtitles on and off from the keyboard (`C`). Turning them off remembers the track, so the
 * next press brings the same one back; with nothing remembered the first track is used.
 * Returns the choice to select, or `undefined` when there are no subtitles to toggle.
 */
export const Captions = {
  toggle: (group: SettingsGroup | undefined, remembered: string | undefined) => {
    if (group === undefined) return undefined;
    if (group.selected !== "off") return "off";
    const tracks = group.choices.filter((c) => c.id !== "off");
    return (tracks.find((c) => c.id === remembered) ?? tracks[0])?.id;
  },
} as const;

function bufferedEnd(el: HTMLMediaElement) {
  const t = el.currentTime;
  for (let i = 0; i < el.buffered.length; i++)
    if (el.buffered.start(i) <= t && t <= el.buffered.end(i)) return el.buffered.end(i);
  return 0;
}

export function Transport(props: TransportProps) {
  const { intent, command, startAtSeconds, autoplay } = props;
  const root = useRef<HTMLElement>(null);
  const media = useRef<HTMLVideoElement & HTMLAudioElement>(null);
  const [time, setTime] = useState<Clock>({ current: 0, duration: 0, buffered: 0, paused: true });
  const [volume, setVolume] = useState<Volume>({ level: 1, muted: false });
  const [scrub, setScrub] = useState<number | null>(null);
  const [failure, setFailure] = useState<string | null>(null);
  const [blocked, setBlocked] = useState(false);
  const [waiting, setWaiting] = useState(true);
  const [settingsOpen, setSettingsOpen] = useState(false);
  const lastSubtitle = useRef<string | undefined>(undefined);
  const [rate, setRate] = useState(1);
  const [upNextDismissed, setUpNextDismissed] = useState(false);
  const [ended, setEnded] = useState(false);
  const [countdown, setCountdown] = useState<number | null>(null);
  const [fullscreen, setFullscreen] = useState(false);
  /** Recent pointer or key activity; lapses after `Player.chromeIdleMs`. */
  const [awake, setAwake] = useState(true);
  /** Keyboard focus is inside the chrome, so it must stay on screen. */
  const [chromeFocus, setChromeFocus] = useState(false);

  useImperativeHandle(props.handle, () => ({
    positionMs: () => (media.current ? media.current.currentTime * 1000 : undefined),
    playing: () => (media.current ? !media.current.paused : undefined),
  }));

  // The player is full-bleed: the page behind it must not show (or scroll) its own scrollbar.
  useEffect(() => ScrollLock.hold(document.body.style), []);

  useEffect(() => {
    const el = media.current;
    if (!el || intent.kind === "Image") return;
    setFailure(null);
    setEnded(false);
    // A room command, when present, decides play state once metadata loads (`apply`).
    const begin = (atSeconds: number | undefined) =>
      StreamStart.begin(el, {
        ...(atSeconds === undefined ? {} : { atSeconds }),
        autoplay: autoplay && !latest.current,
      }).then((outcome) => {
        if (outcome !== "Paused") setBlocked(outcome === "Blocked");
      });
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
            // `startPosition` already seeks.
            void begin(undefined);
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
      void begin(startAtSeconds > 0 && !live ? startAtSeconds : undefined);
    };
    el.src = intent.url;
    el.addEventListener("loadedmetadata", start, { once: true });
    return () => {
      el.removeEventListener("loadedmetadata", start);
      el.removeAttribute("src");
      el.load();
    };
  }, [intent, startAtSeconds, autoplay]);

  const trackElement = useRef<HTMLTrackElement>(null);
  const textTrackUrl = props.textTrack?.url;
  useEffect(() => {
    // `default` only applies when the track is first added; a later pick must be switched on.
    const track = trackElement.current?.track;
    if (track && textTrackUrl !== undefined) track.mode = "showing";
  }, [textTrackUrl, intent]);

  const latest = useRef(command);
  latest.current = command;
  const appliedSeq = useRef<number | undefined>(undefined);
  const nudgeReset = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  useEffect(() => () => clearTimeout(nudgeReset.current), []);
  const apply = (target: SyncCommand | undefined) => {
    const el = media.current;
    // Before metadata loads, seeks and play() are lost; onLoadedMetadata re-applies.
    if (!el || !target || el.readyState < HTMLMediaElement.HAVE_METADATA) return;
    const { action } = target;
    // A reload (track or quality change) re-runs this on new metadata; never replay an old seek.
    if (action.kind === "hard_seek" && appliedSeq.current !== target.seq)
      el.currentTime = action.positionMs / 1000;
    appliedSeq.current = target.seq;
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

  const onSample = useRef(props.onSample);
  onSample.current = props.onSample;
  const sample = (kind: PlaybackSample["kind"]) => {
    const el = media.current;
    if (el)
      onSample.current?.({
        kind,
        paused: el.paused,
        positionMs: el.currentTime * 1000,
        durationMs: el.duration * 1000,
      });
  };

  const onReadiness = useRef(props.onReadiness);
  onReadiness.current = props.onReadiness;
  const activity = useRef<MediaActivity>(BufferReadiness.loading);
  const readiness = (change: Partial<MediaActivity> = {}) => {
    activity.current = { ...activity.current, ...change };
    const el = media.current;
    if (el)
      onReadiness.current?.(
        BufferReadiness.of(
          {
            readyState: el.readyState,
            currentTime: el.currentTime,
            duration: el.duration,
            bufferedEnd: bufferedEnd(el),
          },
          activity.current,
        ),
      );
  };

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
  // Rate changes would fight Watch Together drift correction, so only solo VOD offers them.
  const speedAllowed = props.drift.kind === "Solo" && !live && intent.kind !== "Image";
  useEffect(() => {
    const el = media.current;
    if (el && speedAllowed) el.playbackRate = rate;
  }, [rate, speedAllowed]);
  const settingsGroups: readonly SettingsGroup[] = [
    ...(props.settings ?? []),
    ...(speedAllowed
      ? [
          {
            id: "speed",
            label: "Speed",
            choices: Player.rates.map((r) => ({
              id: String(r),
              label: r === 1 ? "Normal" : `${r}×`,
            })),
            selected: String(rate),
            onSelect: (id: string) => setRate(Number(id)),
          },
        ]
      : []),
  ];
  const hasSettings = settingsGroups.some((g) => g.choices.length > 1);

  const positionMs = time.current * 1000;
  const skipPrompt = live
    ? undefined
    : props.skips?.find((s) => s.startMs <= positionMs && positionMs < s.endMs);
  const { upNext } = props;
  const upNextShown =
    upNext !== undefined &&
    !upNextDismissed &&
    !live &&
    (UpNext.visible(upNext, time.current, time.duration) || ended);
  const autoplaySeconds = upNext?.autoplaySeconds;
  const countingDown =
    upNext !== undefined &&
    upNextShown &&
    autoplaySeconds !== undefined &&
    UpNext.countdownDue(upNext, time.current, ended);
  const playNext = useRef(upNext?.onPlay);
  playNext.current = upNext?.onPlay;
  useEffect(() => {
    if (!countingDown || autoplaySeconds === undefined) {
      setCountdown(null);
      return;
    }
    const startedAt = Date.now();
    setCountdown(autoplaySeconds);
    const timer = setInterval(() => {
      const left = autoplaySeconds - Math.floor((Date.now() - startedAt) / 1000);
      if (left > 0) return setCountdown(left);
      clearInterval(timer);
      playNext.current?.();
    }, Player.countdownTickMs);
    return () => clearInterval(timer);
  }, [countingDown, autoplaySeconds]);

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
    // A modal over the player (such as the Watch Together lobby) owns the keyboard.
    if (target?.closest("dialog[open]")) return;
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
      case "c":
      case "C": {
        const subtitles = settingsGroups.find((g) => g.id === "subtitles");
        const next = Captions.toggle(subtitles, lastSubtitle.current);
        if (subtitles === undefined || next === undefined) return;
        if (subtitles.selected !== "off") lastSubtitle.current = subtitles.selected;
        subtitles.onSelect(next);
        break;
      }
      case "Escape":
        if (settingsOpen) setSettingsOpen(false);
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
    settingsOpen ||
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
    onLoadedMetadata: (event: SyntheticEvent<HTMLMediaElement>) => {
      if (speedAllowed) event.currentTarget.playbackRate = rate;
      apply(latest.current);
      sync();
      syncVolume();
      readiness();
    },
    onTimeUpdate: () => {
      sync();
      sample("Tick");
    },
    onDurationChange: sync,
    onProgress: () => {
      sync();
      readiness({ stalled: false });
    },
    onPlay: () => {
      sync();
      sample("Tick");
    },
    onPause: () => {
      sync();
      sample("Tick");
    },
    onVolumeChange: syncVolume,
    onLoadStart: () => {
      setWaiting(true);
      readiness(BufferReadiness.loading);
    },
    onEmptied: () => readiness(BufferReadiness.loading),
    onWaiting: () => {
      setWaiting(true);
      readiness({ waiting: true });
    },
    onStalled: () => readiness({ stalled: true }),
    onCanPlay: () => {
      setWaiting(false);
      readiness({ waiting: false, stalled: false });
    },
    onCanPlayThrough: () => readiness({ waiting: false, stalled: false }),
    onSeeking: () => readiness({ seeking: true }),
    onSeeked: () => {
      setWaiting(false);
      sample("Seeked");
      readiness({ seeking: false });
    },
    onPlaying: () => {
      setWaiting(false);
      setEnded(false);
      sync();
      readiness({ waiting: false, stalled: false });
    },
    onEnded: () => {
      sync();
      setEnded(true);
    },
    onError: () => {
      setWaiting(false);
      setFailure("The browser could not decode this media. Try another item or browser.");
      // The element has nothing playable left until a new stream loads.
      onReadiness.current?.(false);
    },
  };

  return (
    <section
      ref={root}
      className="mpx-transport"
      data-media={intent.kind === "Image" ? "photo" : intent.media}
      data-chrome={chromeShown ? "shown" : "hidden"}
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
          <Img className="mpx-transport__photo" src={intent.url} alt={props.title} />
        ) : intent.media === "audio" ? (
          <>
            {props.artworkUrl ? (
              <Img className="mpx-transport__artwork" src={props.artworkUrl} alt="" />
            ) : null}
            <audio ref={media} preload="auto" {...mediaEvents} />
          </>
        ) : (
          <video
            ref={media}
            playsInline
            // Buffer ahead even while paused: a Watch Together lobby waits on it.
            preload="auto"
            onClick={() => {
              if (!tapRevealed.current) togglePlay();
            }}
            {...mediaEvents}
          >
            {props.textTrack ? (
              <track
                key={props.textTrack.url}
                ref={trackElement}
                kind="subtitles"
                src={props.textTrack.url}
                label={props.textTrack.label}
                {...(props.textTrack.language ? { srcLang: props.textTrack.language } : {})}
                default
              />
            ) : null}
          </video>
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
      {skipPrompt || upNextShown ? (
        <div className="mpx-transport__prompts">
          {skipPrompt ? (
            <button
              type="button"
              className="mpx-button mpx-transport__skip"
              onClick={() => seekTo(skipPrompt.endMs / 1000)}
            >
              {skipPrompt.label}
            </button>
          ) : null}
          {upNextShown ? (
            <section className="mpx-up-next" aria-label="Up next">
              <p className="mpx-up-next__label">Up Next</p>
              <p className="mpx-up-next__title">{upNext.title}</p>
              {upNext.detail ? <p className="mpx-up-next__detail">{upNext.detail}</p> : null}
              {countdown !== null && autoplaySeconds !== undefined ? (
                <p className="mpx-up-next__countdown" role="timer" aria-live="polite">
                  Playing in {countdown}s
                  <span
                    className="mpx-up-next__meter"
                    aria-hidden="true"
                    style={meter(countdown / autoplaySeconds)}
                  />
                </p>
              ) : null}
              <div className="mpx-up-next__actions">
                <button
                  type="button"
                  className="mpx-button"
                  data-variant="primary"
                  onClick={upNext.onPlay}
                >
                  Play Now
                </button>
                <button
                  type="button"
                  className="mpx-button"
                  data-variant="ghost"
                  onClick={() => setUpNextDismissed(true)}
                >
                  Dismiss
                </button>
              </div>
            </section>
          ) : null}
        </div>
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
          {/* Anchored to the whole bottom bar, so it opens above the scrubber, never over it. */}
          {hasSettings && settingsOpen ? <PlayerSettings groups={settingsGroups} /> : null}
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
              {hasSettings ? (
                <div className="mpx-transport__react">
                  <button
                    type="button"
                    className="mpx-icon-button"
                    aria-expanded={settingsOpen}
                    aria-label="Settings"
                    onClick={() => setSettingsOpen((open) => !open)}
                  >
                    <PlayerIcon name="settings" small />
                  </button>
                </div>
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
