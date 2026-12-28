import {
  type CSSProperties,
  type FocusEvent,
  type ReactNode,
  type Ref,
  type SyntheticEvent,
  useEffect,
  useImperativeHandle,
  useRef,
  useState,
} from "react";
import { cn } from "~/lib/utils";
import type { PlaybackIntent } from "../../client/playback";
import type { Problem } from "../../client/problem";
import { Arbiter, type ArbiterAction } from "../../client/syncplay/arbiter";
import { BufferReadiness, type MediaActivity } from "../../client/syncplay/readiness";
import { Img } from "./Img";
import { PlayerIcon } from "./PlayerIcon";
import { PlayerSettings, type SettingsGroup, type SettingsToggle } from "./PlayerSettings";
import { ProblemText } from "./problem";
import { usePhoneLayout, usePlayerSurface } from "./playerSurface";
import { SeatDots, type SeatView } from "./Room";
import { SeekBar, VolumeSlider } from "./Scrubber";
import { SeekRange } from "./seekRange";
import { Volume } from "./volume";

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
  /** Whether the stream has played out. */
  readonly ended: boolean;
  readonly positionMs: number;
  readonly durationMs: number;
  /** How far a live stream plays behind the newest part the server has. */
  readonly behindLiveMs: number;
  /** Whether a live stream plays the newest part it can. */
  readonly newest: boolean;
};

/** How far along the program on a channel is. Without a guide only `label` is known. */
export type LiveProgress = {
  /** `Live`, or how far behind a paused channel is. */
  readonly label: string;
  readonly fraction?: number;
  readonly left?: string;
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
   * credits marker is reached or the media has ended, so no episode is cut short. Pausing the
   * credits holds it.
   */
  countdownDue: (prompt: UpNextPrompt, currentSeconds: number, ended: boolean, paused = false) =>
    prompt.autoplaySeconds !== undefined &&
    (ended || (!paused && prompt.fromMs !== undefined && currentSeconds * 1000 >= prompt.fromMs)),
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
  /** Under the title: the episode's name after its number, or a tagline. */
  readonly detail?: { readonly code?: string; readonly text: string };
  /** The small line below, e.g. `["1957", "96 min", "Movies"]`. */
  readonly meta?: readonly string[];
  /** Content rating, boxed at the head of the small line. */
  readonly rating?: string;
  /** Who is watching along, at the end of the small line. */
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
  /** What a channel has on, drawn where a video has its seek bar. */
  readonly live?: LiveProgress;
  readonly drift: DriftStatus;
  readonly seats?: readonly SeatView[];
  /** Watch Together room management, opened from the Room button beside the seats. */
  readonly roomPanel?: ReactNode;
  readonly onSeek: (positionMs: number) => void;
  readonly onPlayPause: (paused: boolean, positionMs: number) => void;
  readonly onClose: () => void;
  readonly handle?: Ref<TransportHandle>;
  /** Track pickers (audio, subtitles, quality). Speed is added for solo VOD playback. */
  readonly settings?: readonly SettingsGroup[];
  readonly toggles?: readonly SettingsToggle[];
  /**
   * Loading behind a Watch Together lobby: the media buffers, but the player is neither shown nor
   * listening for keys.
   */
  readonly hidden?: boolean;
  readonly skips?: readonly SkipPrompt[];
  readonly upNext?: UpNextPrompt;
  /** Client-rendered subtitles for video, attached as a native `<track>`. */
  readonly textTrack?: TextTrackSource;
  readonly onSample?: (sample: PlaybackSample) => void;
  /**
   * The server no longer has the open stream. Returns whether another is on its way, which arrives
   * as a new `intent`; otherwise the player says that playback stopped.
   */
  readonly onStreamLost?: () => boolean;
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
/** The one popover open above the bottom bar, if any. */
type Popover = "None" | "Settings" | "Room";
/** Fraction of the Up Next countdown still to run, for its draining meter. */
type MeterVars = CSSProperties & Record<"--left", number>;
const meter = (fraction: number): MeterVars => ({ "--left": fraction });

/** Player behaviour, not styling: how long chrome lingers while playing, and the skip size. */
const Player = {
  chromeIdleMs: 3000,
  /** How close to its end a video counts as finished. */
  endSlackSeconds: 0.5,
  skipSeconds: 10,
  /** Nearer than this to a live stream's end, it would run dry. */
  liveSlackSeconds: 1,
  rates: [0.5, 0.75, 1, 1.25, 1.5, 1.75, 2],
  /** Speed while the picture is held down. */
  holdRate: 2,
  /** How long the "+ 10" of a skip stays; skips within it add up. */
  skipShownMs: 700,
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
  /** Which ways a live stream can skip from here. */
  const [skips, setSkips] = useState(SeekRange.skips(undefined, 0));
  /** The newest moment hls.js can play of a live stream; browsers that play HLS keep their own. */
  const liveEdge = useRef<
    (() => { readonly atSeconds: number; readonly segmentSeconds: number } | undefined) | undefined
  >(undefined);
  const [volume, setVolume] = useState<Volume>({ level: 1, muted: false });
  const [scrub, setScrub] = useState<number | null>(null);
  const [failure, setFailure] = useState<Problem | null>(null);
  const [blocked, setBlocked] = useState(false);
  const [waiting, setWaiting] = useState(true);
  const [popover, setPopover] = useState<Popover>("None");
  const toggle = (target: Exclude<Popover, "None">) =>
    setPopover((open) => (open === target ? "None" : target));
  const lastSubtitle = useRef<string | undefined>(undefined);
  const [rate, setRate] = useState(1);
  const [upNextDismissed, setUpNextDismissed] = useState(false);
  const [ended, setEnded] = useState(false);
  const [countdown, setCountdown] = useState<number | null>(null);
  const [fullscreen, setFullscreen] = useState(false);
  /** The skip just made, shown over the picture for a moment. */
  const [skipped, setSkipped] = useState<number | null>(null);
  /** Recent pointer or key activity; lapses after `Player.chromeIdleMs`. */
  const [awake, setAwake] = useState(true);
  /** Keyboard focus is inside the chrome, so it must stay on screen. */
  const [chromeFocus, setChromeFocus] = useState(false);

  const lost = useRef(props.onStreamLost);
  lost.current = props.onStreamLost;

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
            // Makes `seekable` start where the server's playlist does, not at 0.
            liveDurationInfinity: true,
          });
          let nearest = Number.POSITIVE_INFINITY;
          liveEdge.current = () => {
            const { seekable, currentTime, paused, readyState } = el;
            if (seekable.length === 0) return undefined;
            const end = seekable.end(seekable.length - 1);
            if (!paused && readyState === HTMLMediaElement.HAVE_ENOUGH_DATA)
              nearest = Math.min(nearest, Math.max(Player.liveSlackSeconds, end - currentTime));
            return {
              // hls.js holds back further than a stream may well be playing already.
              atSeconds: Math.max(hls.liveSyncPosition ?? 0, end - nearest),
              segmentSeconds: hls.latestLevelDetails?.targetduration ?? 0,
            };
          };
          // Recover once per kind from fatal network/media errors before giving up.
          const recovered = { network: false, media: false };
          hls.on(Hls.Events.ERROR, (_event, data) => {
            // hls.js retries a 404 for half a minute first, but a dropped session never comes back.
            if (!intent.live && data.response?.code === 404 && lost.current?.()) return;
            if (!data.fatal) return;
            if (data.type === Hls.ErrorTypes.NETWORK_ERROR && !recovered.network) {
              recovered.network = true;
              // Without a parsed manifest there is nothing for `startLoad` to resume.
              if (hls.levels.length === 0) hls.loadSource(intent.url);
              else hls.startLoad();
              return;
            }
            if (data.type === Hls.ErrorTypes.MEDIA_ERROR && !recovered.media) {
              recovered.media = true;
              hls.recoverMediaError();
              return;
            }
            if (intent.live && lost.current?.()) return;
            setFailure({
              text: "Playback stopped because the server no longer answers, or cannot play this. Close the player, then play it again.",
              details: `${data.type}: ${data.details}`,
            });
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
          setFailure({
            text: "The player did not load. Check your connection, then reload this page.",
            details: `hls.js: ${String(cause)}`,
          }),
      );
      return () => {
        cancelled = true;
        liveEdge.current = undefined;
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
    // The room's clock runs on past the end. Playing an ended video would start it over.
    const beforeEnd =
      action.kind === "hard_seek" &&
      action.positionMs / 1000 < el.duration - Player.endSlackSeconds;
    if (el.ended && !target.paused && !beforeEnd) return;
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
        ended: el.ended,
        positionMs: el.currentTime * 1000,
        durationMs: el.duration * 1000,
        behindLiveMs:
          live && el.seekable.length > 0
            ? Math.max(0, el.seekable.end(el.seekable.length - 1) - el.currentTime) * 1000
            : 0,
        // Browsers that play HLS themselves do not say how near live they can get.
        newest: liveEdge.current === undefined || !skipsFrom(el).forward,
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

  const range = (el: HTMLMediaElement) =>
    live
      ? SeekRange.live(el.seekable, liveEdge.current?.()?.atSeconds)
      : SeekRange.recorded(el.duration);
  const skipsFrom = (el: HTMLMediaElement) =>
    SeekRange.skips(range(el), el.currentTime, liveEdge.current?.()?.segmentSeconds);

  const sync = () => {
    const el = media.current;
    if (!el) return;
    setSkips(skipsFrom(el));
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
  const tracks = props.settings ?? [];
  const settingsGroups: readonly SettingsGroup[] = [
    ...tracks.filter((g) => g.id === "quality"),
    ...(speedAllowed
      ? [
          {
            id: "speed",
            label: "Playback Speed",
            choices: Player.rates.map((r) => ({
              id: String(r),
              label: r === 1 ? "Normal" : `${r}×`,
            })),
            selected: String(rate),
            onSelect: (id: string) => setRate(Number(id)),
          },
        ]
      : []),
    ...tracks.filter((g) => g.id !== "quality"),
  ];
  const toggles = props.toggles ?? [];
  const hasSettings = toggles.length > 0 || settingsGroups.some((g) => g.choices.length > 1);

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
    UpNext.countdownDue(upNext, time.current, ended, time.paused);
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
      // The card stays up without a count while the next item loads, or if it cannot start.
      setCountdown(null);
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
    const reach = el ? range(el) : undefined;
    if (!el || reach === undefined) return;
    const target = Math.min(reach.end, Math.max(reach.start, seconds));
    el.currentTime = target;
    // Hold the fill at the target until the element reports it, so it never snaps back.
    setTime((t) => ({ ...t, current: target }));
    if (!live) props.onSeek(target * 1000);
  }

  const skipTimer = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  useEffect(() => () => clearTimeout(skipTimer.current), []);
  const skip = (seconds: number) => {
    const el = media.current;
    if (!el) return;
    const ways = skipsFrom(el);
    // A recording always skips, if only to its start or end.
    if (live && !(seconds > 0 ? ways.forward : ways.back)) return;
    seekTo(el.currentTime + seconds);
    setSkipped((now) =>
      now !== null && Math.sign(now) === Math.sign(seconds) ? now + seconds : seconds,
    );
    clearTimeout(skipTimer.current);
    skipTimer.current = setTimeout(() => setSkipped(null), Player.skipShownMs);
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

  const onWheel = useRef<(event: WheelEvent) => void>(() => {});
  onWheel.current = (event) => {
    const el = media.current;
    const target = event.target instanceof Element ? event.target : null;
    // Zooming belongs to the browser, and an open panel scrolls itself.
    if (!el || event.ctrlKey || target?.closest("[data-player-panel]")) return;
    event.preventDefault();
    wake();
    changeVolume(Volume.scrolled({ level: el.volume, muted: el.muted }, event));
  };
  useEffect(() => {
    const el = root.current;
    // React listens passively, which cannot keep the page from scrolling.
    const listener = (event: WheelEvent) => onWheel.current(event);
    el?.addEventListener("wheel", listener, { passive: false });
    return () => el?.removeEventListener("wheel", listener);
  }, []);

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
    if (props.hidden) return;
    // A modal over the player owns the keyboard.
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
      case "j":
      case "J":
        skip(-Player.skipSeconds);
        break;
      case "l":
      case "L":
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
        if (popover !== "None") setPopover("None");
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
    popover !== "None" ||
    awake ||
    chromeFocus ||
    blocked ||
    failure !== null;

  const layout = usePhoneLayout();
  // Photos and music have no picture to lay controls over, or to turn.
  const phone = layout.phone && video;
  const sideways = layout.sideways && video && props.hidden !== true;
  const surface = usePlayerSurface({
    frame: root,
    sideways,
    swipeCloses: phone,
    holds: speedAllowed && !time.paused,
    onHold: (holding) => {
      const el = media.current;
      if (el) el.playbackRate = holding ? Player.holdRate : rate;
    },
    onClick: togglePlay,
    onDoubleClick: toggleFullscreen,
    onTap: () => {
      if (!chromeShown) return wake();
      setPopover("None");
      setAwake(false);
    },
    onDoubleTap: (side) => skip(side === "Back" ? -Player.skipSeconds : Player.skipSeconds),
    onDismiss: props.onClose,
  });
  const chromeFocusEvents = {
    onFocus: (event: FocusEvent<HTMLElement>) =>
      setChromeFocus(event.target.matches(":focus-visible")),
    onBlur: (event: FocusEvent<HTMLElement>) => {
      if (!event.currentTarget.contains(event.relatedTarget)) setChromeFocus(false);
    },
  };

  const facts = [...(props.meta ?? []), ...(props.subtitle ? [props.subtitle] : [])];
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
      sample("Tick");
      setEnded(true);
    },
    onError: () => {
      // A browser that plays HLS itself names no status, so its first failure may be a dropped
      // session; `onStreamLost` refuses when the reopened stream fails too.
      if (intent.kind === "Hls" && intent.engine === "native" && !intent.live && lost.current?.()) {
        setWaiting(true);
        onReadiness.current?.(false);
        return;
      }
      setWaiting(false);
      setFailure({
        text: "This browser cannot play this file. Try another quality in the settings, or another browser.",
        ...(media.current?.error === null || media.current?.error === undefined
          ? {}
          : { details: `Media error ${media.current.error.code}: ${media.current.error.message}` }),
      });
      // The element has nothing playable left until a new stream loads.
      onReadiness.current?.(false);
    },
  };

  const iconButtonClass =
    "inline-flex size-10 cursor-pointer items-center justify-center rounded-full text-white/90 transition-colors hover:bg-white/15 hover:text-white focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-white/80 disabled:pointer-events-none disabled:opacity-40";

  const centerButtonClass =
    "pointer-events-auto flex cursor-pointer items-center justify-center rounded-full bg-black/50 text-white shadow-lg ring-1 ring-white/20 transition-transform duration-150 active:scale-95 disabled:opacity-50";
  const roomButton = props.roomPanel ? (
    <button
      type="button"
      className={cn(iconButtonClass, "w-auto shrink-0 gap-2 px-2.5 aria-expanded:bg-white/15")}
      aria-expanded={popover === "Room"}
      aria-label="Room"
      onClick={() => toggle("Room")}
    >
      <PlayerIcon name="users" />
      {/* Phones have no room for the dots; the panel lists every seat. */}
      <span className="hidden sm:inline-flex">
        <SeatDots seats={props.seats ?? []} />
      </span>
    </button>
  ) : props.seats && props.seats.length > 0 ? (
    <SeatDots seats={props.seats} />
  ) : null;
  const driftPill =
    props.drift.kind !== "Solo" ? (
      <span
        className={cn(
          "rounded-full px-2.5 whitespace-nowrap py-0.5 text-[11px] font-semibold tabular-nums",
          props.drift.kind === "InSync"
            ? "bg-emerald-500/20 text-emerald-300"
            : props.drift.kind === "Seeking"
              ? "bg-amber-500/20 text-amber-300"
              : "bg-sky-500/20 text-sky-300",
        )}
        data-state={props.drift.kind}
        role="status"
      >
        {DriftStatus.label(props.drift)}
      </span>
    ) : null;
  const settingsButton = hasSettings ? (
    <div className="relative">
      <button
        type="button"
        className={cn(iconButtonClass, "aria-expanded:bg-white/15")}
        aria-expanded={popover === "Settings"}
        aria-label="Settings"
        onClick={() => toggle("Settings")}
      >
        <PlayerIcon name="settings" small />
      </button>
    </div>
  ) : null;

  return (
    <section
      ref={root}
      className={cn(
        "group/transport fixed z-50 flex flex-col bg-black text-white select-none [container-type:size]",
        sideways
          ? "top-1/2 left-1/2 h-svw w-svh -translate-1/2 rotate-90 [--edge-x:max(env(safe-area-inset-top),env(safe-area-inset-bottom))]"
          : "inset-0 [--edge-x:max(env(safe-area-inset-left),env(safe-area-inset-right))]",
        props.hidden && "invisible",
      )}
      inert={props.hidden === true}
      data-media={intent.kind === "Image" ? "photo" : intent.media}
      data-chrome={chromeShown ? "shown" : "hidden"}
      aria-label={`Now playing: ${props.title}`}
      onPointerDown={(event) => {
        // Touching the picture is a gesture of its own (`usePlayerSurface`), which decides.
        if (event.pointerType === "mouse" || event.target !== media.current) wake();
      }}
      onPointerMove={(event) => {
        if (event.pointerType !== "touch") wake();
      }}
    >
      <div className="relative flex min-h-0 flex-1 items-center justify-center overflow-hidden">
        {intent.kind === "Image" ? (
          <Img
            className="mpx-transport__photo max-h-full max-w-full object-contain"
            src={intent.url}
            alt={props.title}
          />
        ) : intent.media === "audio" ? (
          <>
            {props.artworkUrl ? (
              <Img
                className="size-64 rounded-2xl object-cover shadow-2xl ring-1 ring-white/10 sm:size-80"
                src={props.artworkUrl}
                alt=""
              />
            ) : null}
            <audio ref={media} preload="auto" {...mediaEvents} />
          </>
        ) : (
          <video
            ref={media}
            className="size-full touch-none object-contain [-webkit-touch-callout:none]"
            playsInline
            // Buffer ahead even while paused: a Watch Together lobby waits on it.
            preload="auto"
            {...surface.handlers}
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
          className="pointer-events-none absolute top-1/2 left-1/2 size-11 -translate-x-1/2 -translate-y-1/2 animate-spin rounded-full border-2 border-white/25 border-t-white data-[visible=false]:hidden"
          data-visible={waiting && failure === null && !blocked}
          aria-hidden="true"
        />
      )}
      {/* The browser waits for a press before it plays. Phones have a button here already. */}
      {blocked && !phone ? (
        <button
          type="button"
          className={cn(
            centerButtonClass,
            "absolute top-1/2 left-1/2 z-20 size-20 -translate-x-1/2 -translate-y-1/2 hover:bg-black/70",
          )}
          aria-label="Play"
          onClick={togglePlay}
        >
          <PlayerIcon name="play" className="size-10" />
        </button>
      ) : null}
      {skipPrompt || upNextShown ? (
        <div className="pointer-events-none absolute right-4 bottom-28 z-20 flex flex-col items-end gap-3 md:right-6 md:bottom-32">
          {skipPrompt ? (
            <button
              type="button"
              className="pointer-events-auto cursor-pointer rounded-md border border-white/20 bg-black/75 px-4 py-2 text-sm font-semibold text-white shadow-xl backdrop-blur-md transition-colors hover:bg-white/20"
              onClick={() => seekTo(skipPrompt.endMs / 1000)}
            >
              {skipPrompt.label}
            </button>
          ) : null}
          {upNextShown ? (
            <section
              className="pointer-events-auto flex w-72 flex-col gap-2.5 rounded-2xl border border-white/15 bg-black/85 p-4 text-white shadow-2xl backdrop-blur-xl sm:w-80"
              aria-label="Up next"
            >
              <p className="text-[11px] font-semibold tracking-wider text-white/60 uppercase">
                Up Next
              </p>
              <p className="text-base leading-tight font-semibold">{upNext.title}</p>
              {upNext.detail ? <p className="text-xs text-white/70">{upNext.detail}</p> : null}
              {countdown !== null && autoplaySeconds !== undefined ? (
                <p
                  className="flex flex-col gap-1.5 text-xs text-white/80 tabular-nums"
                  role="timer"
                  aria-live="polite"
                >
                  <span>Playing in {countdown}s</span>
                  <span
                    className="relative block h-1 w-full overflow-hidden rounded-full bg-white/20"
                    aria-hidden="true"
                    style={meter(countdown / autoplaySeconds)}
                  >
                    <span
                      className="block h-full rounded-full bg-white transition-[width] duration-300"
                      style={{
                        width: `${Math.max(0, Math.min(1, countdown / autoplaySeconds)) * 100}%`,
                      }}
                    />
                  </span>
                </p>
              ) : null}
              <div className="flex items-center gap-2 pt-1">
                <button
                  type="button"
                  className="flex-1 cursor-pointer rounded-lg bg-white px-3 py-2 text-xs font-semibold text-black transition-colors hover:bg-white/90"
                  data-variant="primary"
                  onClick={upNext.onPlay}
                >
                  Play Now
                </button>
                <button
                  type="button"
                  className="cursor-pointer rounded-lg px-3 py-2 text-xs font-medium text-white/75 transition-colors hover:bg-white/10 hover:text-white"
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
      {phone ? (
        <div
          className="pointer-events-none absolute inset-0 z-10 flex items-center justify-center gap-6 bg-black/30 transition-opacity duration-200 group-data-[chrome=hidden]/transport:invisible group-data-[chrome=hidden]/transport:opacity-0"
          {...chromeFocusEvents}
        >
          <button
            type="button"
            className={cn(centerButtonClass, "size-14")}
            aria-label={`Skip back ${Player.skipSeconds} seconds`}
            disabled={live && !skips.back}
            onClick={() => skip(-Player.skipSeconds)}
          >
            <PlayerIcon name="skipBack" className="size-7" />
          </button>
          <button
            type="button"
            className={cn(centerButtonClass, "size-20")}
            aria-label={time.paused ? "Play" : "Pause"}
            onClick={togglePlay}
          >
            <PlayerIcon name={time.paused ? "play" : "pause"} className="size-10" />
          </button>
          <button
            type="button"
            className={cn(centerButtonClass, "size-14")}
            aria-label={`Skip forward ${Player.skipSeconds} seconds`}
            disabled={live && !skips.forward}
            onClick={() => skip(Player.skipSeconds)}
          >
            <PlayerIcon name="skipForward" className="size-7" />
          </button>
        </div>
      ) : null}
      {surface.holding ? (
        <p
          className="pointer-events-none absolute top-6 left-1/2 z-20 -translate-x-1/2 rounded-full bg-black/60 px-3 py-1.5 text-sm font-semibold"
          role="status"
        >
          {Player.holdRate}× speed
        </p>
      ) : null}
      {skipped === null ? null : (
        <p
          className={cn(
            "pointer-events-none absolute inset-y-0 z-20 flex w-1/2 items-center px-16 text-xl font-semibold tabular-nums drop-shadow-md",
            skipped > 0 ? "right-0 justify-end" : "left-0",
          )}
          role="status"
        >
          {skipped > 0 ? "+" : "-"} {Math.abs(skipped)}
        </p>
      )}
      <header
        className="pointer-events-none absolute inset-x-0 top-0 z-20 grid grid-cols-[1fr_auto] items-start gap-4 bg-linear-to-b from-black/80 via-black/40 to-transparent px-[max(1.5rem,var(--edge-x))] pt-[max(1.5rem,env(safe-area-inset-top))] pb-12 transition-opacity duration-200 group-data-[chrome=hidden]/transport:opacity-0"
        data-edge="top"
        {...chromeFocusEvents}
      >
        <div className="min-w-0 max-w-4xl">
          <h1 className="line-clamp-2 text-2xl font-bold md:text-3xl">{props.title}</h1>
          {props.detail ? (
            <div className="mt-2 flex items-center gap-2 text-white/90">
              {props.detail.code ? (
                <span className="shrink-0 rounded bg-white/20 px-2 py-1 text-sm font-medium">
                  {props.detail.code}
                </span>
              ) : null}
              <p className="line-clamp-1 text-lg">{props.detail.text}</p>
            </div>
          ) : null}
          {facts.length > 0 || props.rating ? (
            <p className="mt-2 flex flex-wrap items-center gap-x-4 gap-y-1 text-sm text-white/70">
              {props.rating ? (
                <span className="rounded border border-white/30 px-1 text-xs">{props.rating}</span>
              ) : null}
              {facts.map((fact) => (
                <span key={fact}>{fact}</span>
              ))}
            </p>
          ) : null}
        </div>
        {/* Pulled out alike on both sides, so Close sits as far from the top as from the right. */}
        <div className="pointer-events-auto -mt-2.5 -mr-2.5 flex items-center gap-1 group-data-[chrome=hidden]/transport:pointer-events-none">
          {phone ? (
            <>
              {driftPill}
              {roomButton}
              {settingsButton}
            </>
          ) : null}
          <button
            type="button"
            className={iconButtonClass}
            aria-label="Close"
            onClick={props.onClose}
          >
            <PlayerIcon name="close" />
          </button>
        </div>
      </header>
      {intent.kind === "Image" ? null : (
        <div
          className="pointer-events-auto absolute inset-x-0 bottom-0 z-30 flex flex-col gap-3 bg-linear-to-t from-black/90 via-black/60 to-transparent px-[max(1.5rem,var(--edge-x))] pt-10 pb-[max(0.875rem,env(safe-area-inset-bottom))] transition-opacity duration-200 group-data-[chrome=hidden]/transport:pointer-events-none group-data-[chrome=hidden]/transport:opacity-0"
          data-edge="bottom"
          {...chromeFocusEvents}
        >
          {/* Anchored to the whole bottom bar, so it opens above the scrubber, never over it. */}
          {hasSettings && popover === "Settings" ? (
            <PlayerSettings groups={settingsGroups} toggles={toggles} />
          ) : null}
          {popover === "Room" ? props.roomPanel : null}
          {failure ? (
            <ProblemText
              problem={failure}
              className="rounded-lg bg-red-500/20 px-3 py-2 text-red-200"
            />
          ) : null}
          {live ? (
            <div className="flex items-center gap-3">
              <span className="inline-flex items-center gap-1.5 rounded-full bg-red-600 px-2.5 py-0.5 text-[11px] font-bold tracking-wide text-white uppercase">
                <span className="size-1.5 rounded-full bg-current" aria-hidden="true" />
                {props.live?.label ?? "Live"}
              </span>
              {props.live?.fraction === undefined ? null : (
                <div
                  className="h-1 min-w-0 flex-1 overflow-hidden rounded-full bg-white/25"
                  role="progressbar"
                  aria-label="Program progress"
                  aria-valuenow={Math.round(props.live.fraction * 100)}
                >
                  <div
                    className="h-full rounded-full bg-red-600"
                    style={{ width: `${props.live.fraction * 100}%` }}
                  />
                </div>
              )}
              {props.live?.left === undefined ? null : (
                <span className="font-mono text-xs text-white/80 tabular-nums">
                  −{props.live.left}
                </span>
              )}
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
          {phone ? null : (
            <div className="grid grid-cols-[1fr_auto_1fr] items-center gap-2">
              <div className="flex min-w-0 items-center gap-2.5" data-side="start">
                {roomButton}
                {driftPill}
              </div>
              <div className="flex items-center justify-center gap-2">
                <button
                  type="button"
                  className={iconButtonClass}
                  aria-label={`Skip back ${Player.skipSeconds} seconds`}
                  disabled={live && !skips.back}
                  onClick={() => skip(-Player.skipSeconds)}
                >
                  <PlayerIcon name="skipBack" />
                </button>
                <button
                  type="button"
                  className={iconButtonClass}
                  data-size="large"
                  aria-label={time.paused ? "Play" : "Pause"}
                  onClick={togglePlay}
                >
                  <PlayerIcon name={time.paused ? "play" : "pause"} className="size-6" />
                </button>
                <button
                  type="button"
                  className={iconButtonClass}
                  aria-label={`Skip forward ${Player.skipSeconds} seconds`}
                  disabled={live && !skips.forward}
                  onClick={() => skip(Player.skipSeconds)}
                >
                  <PlayerIcon name="skipForward" />
                </button>
              </div>
              <div className="-mr-2.5 flex items-center justify-end gap-1.5" data-side="end">
                {/* Phones use hardware volume; dropping it there keeps Play/Pause centered. */}
                <div className="hidden items-center gap-0 sm:mr-2 sm:flex">
                  <button
                    type="button"
                    className={iconButtonClass}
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
                {settingsButton}
                <button
                  type="button"
                  className={iconButtonClass}
                  aria-label={fullscreen ? "Exit fullscreen" : "Fullscreen"}
                  onClick={toggleFullscreen}
                >
                  <PlayerIcon name={fullscreen ? "minimize" : "maximize"} small />
                </button>
              </div>
            </div>
          )}
        </div>
      )}
    </section>
  );
}
