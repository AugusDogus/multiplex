import { ChevronLeft, ChevronRight } from "lucide-react";
import { type ReactNode, type Ref, useEffect, useImperativeHandle, useRef, useState } from "react";
import { Storage } from "~/app/storage";
import { cn } from "~/lib/utils";
import type { PlaybackIntent } from "../../client/playback";
import type { Problem } from "../../client/problem";
import type { ArbiterAction } from "../../client/syncplay/arbiter";
import { CaptionLines, CaptionTracks, type TextTrackSource, useCaptions } from "./captions";
import { CaptionSize } from "./captionSize";
import { useFullscreen } from "./fullscreen";
import { LiveBar, type LiveProgress } from "./LiveBar";
import { isLive, type PlaybackSample, type Skipped, usePlayback } from "./playback";
import { usePlayerChrome } from "./playerChrome";
import { usePlayerKeys, usePlayerWheel } from "./playerKeys";
import type { SyncCommand } from "./playerSync";
import { type Flow, Trouble, useTrouble } from "./playerTrouble";
import { type UpNextPrompt, UpNextCard, useUpNext } from "./UpNextCard";
import { PlayerIcon } from "./PlayerIcon";
import { PlayerSettings, type SettingsGroup, type SettingsToggle } from "./PlayerSettings";
import { usePhoneLayout, usePlayerSurface } from "./playerSurface";
import { SeatDots, type SeatView } from "./Room";
import { SeekBar, VolumeSlider } from "./Scrubber";
import type { Interruption, StreamLoss } from "./streamLoss";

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

/** A floating "Skip Intro" style button shown while the playhead is inside a span. */
export type SkipPrompt = {
  readonly label: string;
  readonly startMs: number;
  readonly endMs: number;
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

export type TransportHandle = {
  /** Where the player is, or is on its way to. */
  readonly positionMs: () => number | undefined;
  /** Where the player is, for a room's drift correction; unset while it loads. */
  readonly measuredPositionMs: () => number | undefined;
  /** Whether media is playing now, or would if the server sent it; unset before the element mounts. */
  readonly playing: () => boolean | undefined;
  /** How much is loaded after the place it is at. */
  readonly leftSeconds: () => number;
};

export type TransportProps = {
  /** Absent while the server still makes the stream. */
  readonly intent: PlaybackIntent | undefined;
  /** Why there is no stream, when the server would not make one. */
  readonly problem?: Problem;
  readonly title: string;
  /** Under the title: the episode's name after its number, or a tagline. */
  readonly detail?: { readonly code?: string; readonly text: string };
  /** The small line below, e.g. `["1957", "96 min", "Movies"]`. */
  readonly meta?: readonly string[];
  /** Content rating, boxed at the head of the small line. */
  readonly rating?: string;
  /** Who is watching along, at the end of the small line. */
  readonly subtitle?: string;
  /** Resume point in seconds; HLS timelines start at zero so this is a seek, not a URL offset. */
  readonly startAtSeconds: number;
  /** How long the title is, as the server lists it, to show until the stream says so itself. */
  readonly lengthSeconds?: number;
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
  /** Starts a room with what plays, from the same button. `close` puts the panel away. */
  readonly startRoom?: (close: () => void) => ReactNode;
  readonly onSeek: (positionMs: number) => void;
  readonly onPlayPause: (paused: boolean, positionMs: number) => void;
  readonly onClose: () => void;
  readonly handle?: Ref<TransportHandle>;
  /** Track pickers (audio, subtitles, quality). Speed is added for solo VOD playback. */
  readonly settings?: readonly SettingsGroup[];
  /** Whether a speed picked here is kept for the next title. Never in a room. */
  readonly remembersSpeed?: boolean;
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
   * The open stream broke off. Returns whether something is done about it, which can arrive as a new
   * `intent`; otherwise the player says that playback stopped.
   */
  readonly onStreamLost?: (loss: StreamLoss) => boolean;
  /** The server has sent something of the stream that plays. */
  readonly onStreamFlows?: () => void;
  /** What it sent can be played now. */
  readonly onStreamRuns?: () => void;
  /** What is done about a stream that broke off. It shows once nothing is left to play. */
  readonly interruption?: Interruption;
  /** Starts the stream again where it stopped. Resolves to why it did not, if it did not. */
  readonly onRetry?: () => Promise<Problem | undefined>;
  /** Whether the picture moves, stands still for data, or has stopped. */
  readonly onFlow?: (flow: Flow) => void;
  /**
   * Whether the media can play smoothly now, re-read on every buffer and network event (repeats
   * included). Watch Together publishes it as SyncPlay `Set.ready`.
   */
  readonly onReadiness?: (ready: boolean) => void;
  /** Overlay on the stage, such as a room notice. */
  readonly children?: ReactNode;
};

/** The one popover open above the bottom bar, if any. */
type Popover = "None" | "Settings" | "Room";
/** Player behaviour, not styling. */
const Player = {
  skipSeconds: 10,
  rates: [0.5, 0.75, 1, 1.25, 1.5, 1.75, 2],
  /** Speed while the picture is held down. */
  holdRate: 2,
} as const;

/**
 * Subtitles on and off from the keyboard (`C`). Turning them off remembers the track, so the
 * next press brings the same one back; with nothing remembered the first track is used.
 * Returns the choice to select, or `undefined` when there are no subtitles to toggle.
 */
export const SubtitleKey = {
  toggle: (group: SettingsGroup | undefined, remembered: string | undefined) => {
    if (group === undefined) return undefined;
    if (group.selected !== "off") return "off";
    const tracks = group.choices.filter((c) => c.id !== "off");
    return (tracks.find((c) => c.id === remembered) ?? tracks[0])?.id;
  },
} as const;

/** The speed a title starts at: the one last picked, if that is still one of the choices. */
const startRate = (remembered: boolean) =>
  (remembered ? Player.rates.find((rate) => rate === Storage.speed()) : undefined) ?? 1;
/** What a skip added up to, on the side it went to. */
function SkipNotice(props: { readonly skipped: Skipped; readonly hasRipple: boolean }) {
  const { seconds } = props.skipped;
  const isForward = seconds > 0;
  const chevron = "size-7 shrink-0 motion-reduce:animate-none";
  return (
    <div
      className={cn(
        "pointer-events-none absolute inset-y-0 z-20 flex w-1/2 items-center gap-2 overflow-hidden px-16 text-white drop-shadow-lg drop-shadow-black/70",
        props.hasRipple && "bg-black/20",
        isForward ? "right-0 justify-end" : "left-0",
      )}
      role="status"
    >
      {props.hasRipple ? (
        <span
          className={cn(
            "animate-skip-ripple absolute top-1/2 size-72 -translate-y-1/2 rounded-full bg-white/20 motion-reduce:hidden",
            isForward ? "-right-36" : "-left-36",
          )}
          aria-hidden="true"
        />
      ) : null}
      {isForward ? null : (
        <ChevronLeft className={cn(chevron, "animate-skip-back")} strokeWidth={2.5} aria-hidden />
      )}
      <span className="animate-skip-label text-xl font-semibold tabular-nums motion-reduce:animate-none">
        {isForward ? "+" : "-"} {Math.abs(seconds)}
      </span>
      {isForward ? (
        <ChevronRight
          className={cn(chevron, "animate-skip-forward")}
          strokeWidth={2.5}
          aria-hidden
        />
      ) : null}
    </div>
  );
}

export function Transport(props: TransportProps) {
  const { intent } = props;
  const root = useRef<HTMLElement>(null);
  const media = useRef<HTMLVideoElement>(null);
  const live = intent === undefined ? props.live !== undefined : isLive(intent);
  // Rate changes would fight Watch Together drift correction, so only solo VOD offers them.
  const speedAllowed = props.drift.kind === "Solo" && !live;
  const playback = usePlayback(media, {
    intent,
    live,
    title: props.title,
    startAtSeconds: props.startAtSeconds,
    autoplay: props.autoplay,
    command: props.command,
    speedAllowed,
    startRate: () => startRate(props.remembersSpeed === true),
    followsDrag: props.roomPanel === undefined,
    onSeek: props.onSeek,
    onPlayPause: props.onPlayPause,
    onSample: props.onSample,
    lengthSeconds: props.lengthSeconds,
    onStreamLost: props.onStreamLost,
    onStreamFlows: props.onStreamFlows,
    onStreamRuns: props.onStreamRuns,
    onReadiness: props.onReadiness,
  });
  const { time, skips, scrub, volume, blocked, togglePlay, seekTo, skip } = playback;
  const failure = props.problem ?? playback.failure;
  const isStuck = playback.isStuck && failure === null;
  const { interruption } = props;
  const { trouble, flow } = useTrouble(
    { isStuck, ended: playback.ended, failure, interruption },
    props.onFlow,
  );
  const chrome = usePlayerChrome();
  // Waiting for the server does not use up the time that the controls show.
  const hasStream = intent !== undefined;
  const wake = useRef(chrome.wake);
  wake.current = chrome.wake;
  useEffect(() => {
    if (hasStream) wake.current();
  }, [hasStream]);
  const fullscreen = useFullscreen();
  const upNext = useUpNext(live ? undefined : props.upNext, time, playback.ended);
  const [popover, setPopover] = useState<Popover>("None");
  const toggle = (target: Exclude<Popover, "None">) =>
    setPopover((open) => (open === target ? "None" : target));
  /** Where the mouse is on the screen. */
  const pointer = useRef({ x: Number.NaN, y: Number.NaN });
  const lastSubtitle = useRef<string | undefined>(undefined);

  useImperativeHandle(props.handle, () => ({
    positionMs: playback.positionMs,
    measuredPositionMs: playback.measuredPositionMs,
    playing: playback.playing,
    leftSeconds: playback.leftSeconds,
  }));

  // The player is full-bleed: the page behind it must not show (or scroll) its own scrollbar.
  useEffect(() => ScrollLock.hold(document.body.style), []);

  const [captionSize, setCaptionSize] = useState(Storage.captionSize);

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
            selected: String(playback.rate),
            onSelect: (id: string) => {
              playback.setRate(Number(id));
              if (props.remembersSpeed) Storage.saveSpeed(Number(id));
              return Promise.resolve();
            },
          },
        ]
      : []),
    ...tracks.filter((g) => g.id !== "quality"),
    // The server draws the others into the picture, at a size of its own.
    ...(props.textTrack === undefined
      ? []
      : [
          {
            id: "subtitleSize",
            label: "Subtitle Size",
            choices: CaptionSize.choices,
            selected: captionSize,
            onSelect: (id: string) => {
              const size = CaptionSize.parse(id);
              if (size === undefined) return;
              setCaptionSize(size);
              Storage.saveCaptionSize(size);
            },
          },
        ]),
  ];
  const toggles = props.toggles ?? [];
  const hasSettings = toggles.length > 0 || settingsGroups.some((g) => g.choices.length > 1);

  /** Nothing of the stream is here yet: the bar shows where it will start. */
  const isOpening =
    failure === null && !blocked && (intent === undefined || (!live && !(time.duration > 0)));
  /** It starts by itself as soon as it can, which is no pause. */
  const willPlay = props.command === undefined ? props.autoplay : !props.command.paused;
  const isPaused = time.paused && !(isOpening && willPlay);
  const positionMs = time.current * 1000;
  // The card that leads to what comes next takes the place of the button that leads past the credits.
  const skipPrompt =
    live || upNext.shown
      ? undefined
      : props.skips?.find((s) => s.startMs <= positionMs && positionMs < s.endMs);
  function toggleCaptions() {
    const subtitles = settingsGroups.find((g) => g.id === "subtitles");
    const next = SubtitleKey.toggle(subtitles, lastSubtitle.current);
    if (subtitles === undefined || next === undefined) return false;
    if (subtitles.selected !== "off") lastSubtitle.current = subtitles.selected;
    void subtitles.onSelect(next);
    return true;
  }
  const skipWay = (way: "Back" | "Forward") =>
    skip(way === "Back" ? -Player.skipSeconds : Player.skipSeconds);
  usePlayerKeys({
    hidden: props.hidden === true,
    onUse: chrome.wake,
    onPlayPause: togglePlay,
    onSkip: skipWay,
    onVolume: playback.stepVolume,
    // A room would send every one of these to everybody in it.
    onJump: props.roomPanel ? undefined : playback.jump,
    onMute: playback.toggleMute,
    onFullscreen: fullscreen.toggle,
    onCaptions: toggleCaptions,
    onEscape: () => {
      if (popover !== "None") setPopover("None");
      else props.onClose();
    },
  });
  usePlayerWheel(root, (event) => {
    if (!playback.scrollVolume(event)) return false;
    chrome.wake();
    return true;
  });

  const chromeShown =
    time.paused ||
    scrub !== null ||
    popover !== "None" ||
    chrome.isInUse ||
    blocked ||
    trouble !== null;

  const layout = usePhoneLayout();
  const { phone } = layout;
  const captions = useCaptions(props.textTrack, chromeShown);
  const sideways = layout.sideways && props.hidden !== true;
  const surface = usePlayerSurface({
    frame: root,
    sideways,
    swipeCloses: phone,
    holds: speedAllowed && !time.paused,
    onHold: (holding) => playback.holdRate(holding ? Player.holdRate : null),
    onClick: togglePlay,
    onDoubleClick: fullscreen.toggle,
    onTap: () => {
      if (!chromeShown) return chrome.wake();
      setPopover("None");
      chrome.hide();
    },
    onDoubleTap: (way) => {
      skipWay(way);
      // The first tap brought the controls, which nobody asked for.
      chrome.hide();
    },
    onDismiss: props.onClose,
  });
  const facts = [...(props.meta ?? []), ...(props.subtitle ? [props.subtitle] : [])];
  const iconButtonClass =
    "inline-flex size-10 cursor-pointer items-center justify-center rounded-full text-white/90 transition-colors hover:bg-white/15 hover:text-white focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-white/80 disabled:pointer-events-none disabled:opacity-40";

  const centerButtonClass =
    "pointer-events-auto flex cursor-pointer items-center justify-center rounded-full bg-black/50 text-white shadow-lg ring-1 ring-white/20 transition-transform duration-150 active:scale-95 disabled:opacity-50";
  const roomPanel = props.roomPanel ?? props.startRoom?.(() => setPopover("None"));
  const roomButton = roomPanel ? (
    <button
      type="button"
      className={cn(iconButtonClass, "w-auto shrink-0 gap-2 px-2.5 aria-expanded:bg-white/15")}
      aria-expanded={popover === "Room"}
      aria-label={props.roomPanel ? "Room" : "Watch Together"}
      onClick={() => toggle("Room")}
    >
      <PlayerIcon name="users" />
      {/* Where there is no room for the dots, the panel lists every seat. */}
      {props.roomPanel ? (
        <span className={cn("hidden", phone ? "sm:inline-flex" : "lg:inline-flex")}>
          <SeatDots seats={props.seats ?? []} />
        </span>
      ) : null}
    </button>
  ) : props.seats && props.seats.length > 0 ? (
    <SeatDots seats={props.seats} />
  ) : null;
  // The room's clock runs on past the end, where there is nothing to be in sync with.
  const driftPill =
    // A picture that stands still is not in sync with anybody, whatever the room last said.
    props.drift.kind !== "Solo" &&
    !playback.ended &&
    (flow === "Playing" || props.drift.kind !== "InSync") ? (
      <span
        className={cn(
          "truncate rounded-full px-2.5 py-0.5 text-[11px] font-semibold tabular-nums",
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
        "group/transport fixed z-50 flex flex-col bg-black text-white select-none [container-type:size] data-[chrome=hidden]:cursor-none",
        sideways
          ? "top-1/2 left-1/2 h-svw w-svh -translate-1/2 rotate-90 [--edge-x:max(env(safe-area-inset-top),env(safe-area-inset-bottom))]"
          : "inset-0 [--edge-x:max(env(safe-area-inset-left),env(safe-area-inset-right))]",
        props.hidden && "invisible",
      )}
      inert={props.hidden === true}
      data-media="video"
      data-chrome={chromeShown ? "shown" : "hidden"}
      data-menu={popover === "None" ? undefined : "open"}
      aria-label={`Now playing: ${props.title}`}
      onPointerDown={(event) => {
        // Touching the picture is a gesture of its own (`usePlayerSurface`), which decides.
        if (event.pointerType === "mouse" || event.target !== media.current) chrome.wake();
      }}
      onPointerMove={(event) => {
        const { pointerType, screenX, screenY } = event;
        // Browsers also report a move when only the picture under a resting pointer changed.
        if (
          pointerType === "touch" ||
          (pointer.current.x === screenX && pointer.current.y === screenY)
        )
          return;
        pointer.current = { x: screenX, y: screenY };
        chrome.wake();
      }}
    >
      <div className="relative flex min-h-0 flex-1 items-center justify-center overflow-hidden">
        <video
          ref={media}
          className={cn(
            "size-full touch-none object-contain [-webkit-touch-callout:none]",
            CaptionSize.cue(captionSize),
          )}
          playsInline
          // Buffer ahead even while paused: a Watch Together lobby waits on it.
          preload="auto"
          {...surface.handlers}
          {...playback.events}
        >
          <CaptionTracks source={props.textTrack} captions={captions} />
        </video>
        {props.children}
      </div>
      <CaptionLines
        lines={captions.lines}
        size={captionSize}
        place={chromeShown ? (phone ? "AbovePhoneControls" : "AboveControls") : "Bottom"}
      />
      <span
        className="pointer-events-none absolute top-1/2 left-1/2 size-11 -translate-x-1/2 -translate-y-1/2 animate-spin rounded-full border-2 border-white/25 border-t-white data-[visible=false]:hidden"
        data-visible={playback.waiting && trouble?.hasStopped !== true && !blocked}
        aria-hidden="true"
      />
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
      {skipPrompt || upNext.shown ? (
        <div
          className={cn(
            "pointer-events-none absolute z-20 flex flex-col gap-3",
            popover === "None"
              ? "right-4 bottom-28 items-end md:right-6 md:bottom-32"
              : // An open menu has that corner: beside it, or above it where the player is narrow.
                "top-36 right-4 items-end @xl:top-auto @xl:right-auto @xl:left-4 @xl:max-w-[calc(100%-23rem)] @xl:items-start md:@xl:left-6",
            // A phone has only its seek bar down there, and the title not far above.
            popover !== "None" && (phone ? "@xl:bottom-20" : "@xl:bottom-28 md:@xl:bottom-32"),
          )}
        >
          {skipPrompt ? (
            <button
              type="button"
              className="pointer-events-auto cursor-pointer rounded-md border border-white/20 bg-black/75 px-4 py-2 text-sm font-semibold text-white shadow-xl backdrop-blur-md transition-colors hover:bg-white/20"
              onClick={() => seekTo(skipPrompt.endMs / 1000)}
            >
              {skipPrompt.label}
            </button>
          ) : null}
          {upNext.shown ? (
            <UpNextCard
              prompt={upNext.shown}
              countdown={upNext.countdown}
              onDismiss={upNext.dismiss}
            />
          ) : null}
        </div>
      ) : null}
      {phone ? (
        <div
          className={cn(
            "pointer-events-none absolute inset-0 z-10 flex items-center justify-center gap-6 bg-black/30 transition-opacity duration-200 group-data-[chrome=hidden]/transport:invisible group-data-[chrome=hidden]/transport:opacity-0",
            // Under an open menu, where a press only closes that.
            popover !== "None" && "invisible opacity-0",
          )}
          {...chrome.focusEvents}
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
            aria-label={isPaused ? "Play" : "Pause"}
            disabled={isOpening || intent === undefined}
            onClick={togglePlay}
          >
            <PlayerIcon name={isPaused ? "play" : "pause"} className="size-10" />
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
      {playback.skipped === null ? null : (
        <SkipNotice key={playback.skipped.turn} skipped={playback.skipped} hasRipple={phone} />
      )}
      <header
        className="pointer-events-none absolute inset-x-0 top-0 z-20 grid grid-cols-[1fr_auto] items-start gap-4 bg-linear-to-b from-black/80 via-black/40 to-transparent px-[max(1.5rem,var(--edge-x))] pt-[max(1.5rem,env(safe-area-inset-top))] pb-12 transition-opacity duration-200 group-data-[chrome=hidden]/transport:opacity-0"
        data-edge="top"
        {...chrome.focusEvents}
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
      <div
        className="pointer-events-auto absolute inset-x-0 bottom-0 z-30 flex flex-col gap-3 bg-linear-to-t from-black/90 via-black/60 to-transparent px-[max(1.5rem,var(--edge-x))] pt-10 pb-[max(0.875rem,env(safe-area-inset-bottom))] transition-opacity duration-200 group-data-[chrome=hidden]/transport:pointer-events-none group-data-[chrome=hidden]/transport:opacity-0"
        data-edge="bottom"
        {...chrome.focusEvents}
      >
        {/* Beside an open menu a press only closes it, whatever it lands on. */}
        {popover === "None" ? null : (
          <div
            className="fixed inset-0 z-10"
            data-player-backdrop=""
            aria-hidden="true"
            onClick={() => setPopover("None")}
          />
        )}
        {/* Anchored to the whole bottom bar, so it opens above the scrubber, never over it. */}
        {hasSettings && popover === "Settings" ? (
          <PlayerSettings groups={settingsGroups} toggles={toggles} />
        ) : null}
        {popover === "Room" ? roomPanel : null}
        {trouble === null ? null : (
          <Trouble
            problem={trouble.problem}
            hasStopped={trouble.hasStopped}
            onRetry={props.onRetry}
            onFailed={playback.fail}
          />
        )}
        {live ? (
          <LiveBar program={props.live} />
        ) : (
          <SeekBar
            current={scrub ?? (isOpening ? props.startAtSeconds : time.current)}
            duration={isOpening ? (props.lengthSeconds ?? Number.NaN) : time.duration}
            isOpening={isOpening}
            buffered={time.buffered}
            onScrub={playback.dragTo}
            onCommit={seekTo}
          />
        )}
        {phone ? null : (
          <div className="grid grid-cols-[1fr_auto_1fr] items-center gap-2">
            <div className="flex min-w-0 items-center gap-2.5" data-side="start">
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
                aria-label={isPaused ? "Play" : "Pause"}
                disabled={isOpening || intent === undefined}
                onClick={togglePlay}
              >
                <PlayerIcon name={isPaused ? "play" : "pause"} className="size-6" />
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
                  onClick={playback.toggleMute}
                >
                  <PlayerIcon
                    name={volume.muted || volume.level === 0 ? "volumeOff" : "volume"}
                    small
                  />
                </button>
                <VolumeSlider
                  level={volume.level}
                  muted={volume.muted}
                  onChange={playback.changeVolume}
                />
              </div>
              {roomButton}
              {settingsButton}
              <button
                type="button"
                className={iconButtonClass}
                aria-label={fullscreen.on ? "Exit fullscreen" : "Fullscreen"}
                onClick={fullscreen.toggle}
              >
                <PlayerIcon name={fullscreen.on ? "minimize" : "maximize"} small />
              </button>
            </div>
          </div>
        )}
      </div>
    </section>
  );
}
