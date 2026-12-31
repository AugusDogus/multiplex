/** The music that plays while the viewer browses: a bar under the page, which opens into a player. */
import {
  ChevronDown,
  ListMusic,
  Music as Note,
  Pause,
  Play,
  SkipBack,
  SkipForward,
  Volume2,
  VolumeX,
  X,
} from "lucide-react";
import {
  type ReactNode,
  type RefObject,
  useEffect,
  useImperativeHandle,
  useRef,
  useState,
} from "react";
import { createPortal } from "react-dom";
import { Library, type MediaItem } from "../client/library";
import { PlayQueue } from "../client/playQueue";
import type { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { PlayerSettings, type PlaybackSample, type TransportHandle } from "../components/ui";
import { usePlayback } from "../components/ui/playback";
import { PlayerIcon } from "../components/ui/PlayerIcon";
import { usePlayerKeys, usePlayerWheel } from "../components/ui/playerKeys";
import { Trouble, type TroubleProps, TryAgain, useTrouble } from "../components/ui/playerTrouble";
import { ProblemText } from "../components/ui/problem";
import { clock, SeekBar, VolumeSlider } from "../components/ui/Scrubber";
import { Spinner } from "../components/ui/spinner";
import type { Interruption } from "../components/ui/streamLoss";
import { cn } from "../lib/utils";
import { songThumb, songLine } from "./songs";
import type { Music, Playing } from "./music";
import { ServerImages, useServerImage } from "./serverImages";
import type { Reachability } from "./serverWatch";
import { useNotice } from "./useNotice";
import {
  type Planned,
  type Resume,
  type TrackSettings,
  useProgress,
  useTrackSettings,
  useTranscodeSession,
} from "./Watch";

type PlayerProps = {
  readonly music: Music;
  /** Whether the player covers the page, rather than being a bar under it. */
  readonly isOpen: boolean;
  readonly onOpen: () => void;
  readonly onMinimize: () => void;
  /** Whether a server is there. */
  readonly reachOf: (machineIdentifier: string) => Reachability;
  /** After a song's final report lands, so what was begun can be shown as such. */
  readonly onProgressSaved: () => void;
};

export function MusicPlayer(props: PlayerProps) {
  const { playing } = props.music;
  /** The last stream that opened: the player keeps it until the next song has one. */
  const last = useRef<Planned>(undefined);
  if (playing === undefined) last.current = undefined;
  else if (playing.stream.kind === "Open") last.current = playing.stream.planned;
  if (playing === undefined) return null;
  return (
    <ServerImages client={playing.client} server={playing.server}>
      {last.current === undefined ? (
        <FirstSong {...props} playing={playing} />
      ) : (
        <Player {...props} playing={playing} planned={last.current} />
      )}
    </ServerImages>
  );
}

/** What there is to show until the first song has a stream. */
function FirstSong(props: PlayerProps & { readonly playing: Playing }) {
  return (
    <Faces {...props} controls={undefined} trouble={useMusicTrouble(props, undefined, undefined)} />
  );
}

/** What is wrong with the song asked for, if anything is, and how to have it after all. */
function useMusicTrouble(
  { music, playing: { stream } }: PlayerProps & { readonly playing: Playing },
  playback: Playback | undefined,
  /** Opens the stream again where it stood. */
  reopen: TroubleProps["onRetry"],
  interruption?: Interruption,
): TroubleProps | undefined {
  const isOpen = stream.kind === "Open";
  const failure =
    stream.kind === "Failed" ? stream.problem : isOpen ? playback?.failure : undefined;
  const { trouble } = useTrouble(
    {
      isStuck: stream.kind === "Opening" || (isOpen && (playback?.isStuck ?? false)),
      ended: false,
      failure: failure ?? null,
      interruption: isOpen ? interruption : undefined,
    },
    undefined,
  );
  if (trouble === null) return undefined;
  return {
    ...trouble,
    onRetry: isOpen ? reopen : music.retry,
    onFailed: (why) => playback?.fail(why),
  };
}

const Skip = {
  seconds: 10,
  /** Previous starts the song over once it is past this, and goes to the one before until then. */
  restartsAfterSeconds: 3,
  /** How long before its end a song has the next one made ready. */
  prepareSeconds: 20,
} as const;

const rates = [0.5, 0.75, 1, 1.25, 1.5, 1.75, 2];

function Player(props: PlayerProps & { readonly playing: Playing; readonly planned: Planned }) {
  const { music, playing } = props;
  const { turn, stream } = playing;
  const media = useRef<HTMLAudioElement>(null);
  const reports = useRef<Reports>(null);
  const handle = useRef<TransportHandle>(null);
  useImperativeHandle(handle, () => ({
    positionMs: () => playback.positionMs(),
    measuredPositionMs: () => undefined,
    playing: () => playback.playing(),
    leftSeconds: () => playback.leftSeconds(),
  }));
  /** The stream of this song opened again, after the server dropped the first. */
  const [reopened, setReopened] = useState<{
    readonly turn: number;
    readonly planned: Planned;
    readonly resume: Resume;
  }>();
  const again = reopened?.turn === turn ? reopened : undefined;
  const planned = again?.planned ?? props.planned;
  const playback = usePlayback(media, {
    intent: planned.intent,
    title: String(turn),
    // Opening an item plays it from its resume point.
    startAtSeconds: again?.resume.atSeconds ?? Library.resumeMs(planned.item) / 1000,
    autoplay: again?.resume.autoplay ?? true,
    command: undefined,
    speedAllowed: true,
    onSeek: () => {},
    onPlayPause: () => {},
    onSample: (sample) => reports.current?.onSample(sample),
    lengthSeconds: planned.item.duration === undefined ? undefined : planned.item.duration / 1000,
    onStreamLost: (loss) => reports.current?.recovery.onStreamLost(loss) ?? false,
    onStreamFlows: () => reports.current?.recovery.onStreamFlows(),
    onStreamRuns: () => reports.current?.recovery.onStreamRuns(),
    onReadiness: undefined,
  });
  const { time, ended } = playback;
  const isOpening = stream.kind !== "Open";

  // The song before is over as soon as another one is asked for.
  useEffect(() => {
    if (isOpening) media.current?.pause();
  }, [isOpening, turn]);
  const { skip, prepareNext } = music;
  const songEnded = useRef(() => {});
  songEnded.current = () => {
    if (!isOpening) skip(1);
  };
  useEffect(() => {
    if (ended) songEnded.current();
  }, [ended]);
  const endsSoon = !isOpening && time.duration - time.current < Skip.prepareSeconds;
  const prepare = useRef(prepareNext);
  prepare.current = prepareNext;
  useEffect(() => {
    if (endsSoon) prepare.current();
  }, [endsSoon, playing.queue]);

  const controls: Controls = {
    time: isOpening ? { ...time, current: 0, duration: Number.NaN, buffered: 0 } : time,
    playback,
    waiting: isOpening || playback.isStuck,
    previous: () => {
      if (time.current > Skip.restartsAfterSeconds || playing.queue.index === 0) playback.seekTo(0);
      else skip(-1);
    },
  };
  useMediaSession(playing.song, controls, music);
  /** What is done about the stream of this song, if it broke off. */
  const [interruption, setInterruption] = useState<Interruption>();
  const trouble = useMusicTrouble(
    props,
    playback,
    async () => reports.current?.retry(),
    interruption,
  );
  const stands = trouble !== undefined;
  useEffect(() => reports.current?.recovery.onStands(stands), [stands]);

  return (
    <>
      <audio ref={media} preload="auto" {...playback.events} />
      {isOpening ? null : (
        <Reporting
          key={turn}
          handle={reports}
          playing={playing}
          planned={planned}
          player={handle}
          onReplanned={(next, resume) => setReopened({ turn, planned: next, resume })}
          reach={props.reachOf(playing.server.machineIdentifier)}
          onInterruption={setInterruption}
          onSaved={props.onProgressSaved}
        />
      )}
      <Faces {...props} controls={controls} trouble={trouble} />
    </>
  );
}

type Reports = {
  readonly onSample: (sample: PlaybackSample) => void;
  readonly recovery: TrackSettings["recovery"];
  readonly retry: () => Promise<Problem | undefined>;
};

/** Tells the server where one song is, and ends its stream when another takes its place. */
function Reporting(props: {
  readonly handle: RefObject<Reports | null>;
  readonly playing: Playing;
  readonly planned: Planned;
  readonly player: RefObject<TransportHandle | null>;
  readonly onReplanned: (planned: Planned, resume: Resume) => void;
  readonly reach: Reachability;
  readonly onInterruption: (interruption: Interruption | undefined) => void;
  readonly onSaved: () => void;
}) {
  const { client, server } = props.playing;
  const { planned } = props;
  const notices = useNotice();
  const { onSample, stop } = useProgress(client, server, planned.item, notices);
  const { restore, recovery, retry } = useTrackSettings({
    client,
    server,
    planned,
    handle: props.player,
    onReplanned: props.onReplanned,
    notices,
    reach: props.reach,
  });
  const { interruption } = recovery;
  const said = interruption?.problem.text;
  const tell = useRef(props.onInterruption);
  tell.current = props.onInterruption;
  // It is made anew each time this is drawn; its words say whether it is the same.
  useEffect(() => tell.current(interruption), [interruption?.kind, said]);
  useEffect(() => () => tell.current(undefined), []);
  useTranscodeSession({ client, server, planned, onRestore: restore });
  useImperativeHandle(props.handle, () => ({ onSample, recovery, retry }));
  const saved = useRef(props.onSaved);
  saved.current = props.onSaved;
  useEffect(() => () => void stop().then(() => saved.current()), [stop]);
  return null;
}

type Playback = ReturnType<typeof usePlayback>;

type Controls = {
  readonly time: Playback["time"];
  readonly playback: Playback;
  readonly waiting: boolean;
  readonly previous: () => void;
};

/** Hands the keys on a keyboard or headset, and the lock screen, to what plays. */
function useMediaSession(song: MediaItem, controls: Controls, music: Music) {
  const thumb = useServerImage(songThumb(song), 512, 512);
  const { title } = song;
  const artist = song.originalTitle ?? song.grandparentTitle;
  const album = song.parentTitle;
  useEffect(() => {
    if (!("mediaSession" in navigator)) return;
    navigator.mediaSession.metadata = new MediaMetadata({
      title,
      ...(artist === undefined ? {} : { artist }),
      ...(album === undefined ? {} : { album }),
      ...(thumb === undefined ? {} : { artwork: [{ src: thumb, sizes: "512x512" }] }),
    });
  }, [title, artist, album, thumb]);

  const { playback, time } = controls;
  const actions = useRef<Partial<Record<MediaSessionAction, (seconds?: number) => void>>>({});
  actions.current = {
    play: () => time.paused && playback.togglePlay(),
    pause: () => !time.paused && playback.togglePlay(),
    previoustrack: controls.previous,
    nexttrack: () => music.skip(1),
    seekbackward: () => playback.skip(-Skip.seconds),
    seekforward: () => playback.skip(Skip.seconds),
    seekto: (seconds) => seconds !== undefined && playback.seekTo(seconds),
  };
  useEffect(() => {
    if (!("mediaSession" in navigator)) return;
    const names = [
      "play",
      "pause",
      "previoustrack",
      "nexttrack",
      "seekbackward",
      "seekforward",
      "seekto",
    ] as const;
    const set = (name: MediaSessionAction, handler: MediaSessionActionHandler | null) => {
      try {
        navigator.mediaSession.setActionHandler(name, handler);
      } catch {
        // This browser does not know the action, so there is no key for it either.
      }
    };
    for (const name of names) set(name, (details) => actions.current[name]?.(details.seekTime));
    return () => {
      for (const name of names) set(name, null);
      navigator.mediaSession.metadata = null;
    };
  }, []);
}

type FacesProps = PlayerProps & {
  readonly playing: Playing;
  /** Absent until the first song has a stream. */
  readonly controls: Controls | undefined;
  readonly trouble: TroubleProps | undefined;
};

function Faces(props: FacesProps) {
  return (
    <>
      <MusicBar {...props} />
      {props.isOpen ? createPortal(<NowPlaying {...props} />, document.body) : null}
    </>
  );
}

function Artwork(props: {
  readonly song: MediaItem;
  readonly size: number;
  readonly className: string;
}) {
  const src = useServerImage(songThumb(props.song), props.size, props.size);
  const [failed, setFailed] = useState<string>();
  return (
    <span
      className={cn(
        "flex shrink-0 items-center justify-center overflow-hidden bg-current/10",
        props.className,
      )}
    >
      {src === undefined || src === failed ? (
        <Note className="size-1/3 opacity-60" aria-hidden="true" />
      ) : (
        <img src={src} alt="" className="size-full object-cover" onError={() => setFailed(src)} />
      )}
    </span>
  );
}

const share = (time: Playback["time"] | undefined) =>
  time !== undefined && time.duration > 0 ? time.current / time.duration : 0;

/** Sticks to the bottom of the page it is under, above a phone's tabs. */
function MusicBar(props: FacesProps) {
  const { music, playing, controls, trouble } = props;
  const { song, queue } = playing;
  const playback = controls?.playback;
  const isPaused = controls === undefined || controls.time.paused;
  const hasStopped = trouble?.hasStopped ?? false;
  const hasNext = PlayQueue.upNext(queue).length > 0;
  return (
    <section aria-label="Music player">
      <div className="frost text-popover-foreground relative overflow-hidden rounded-xl border bg-(--dialog-surface) shadow-lg">
        {trouble === undefined ? null : (
          <div className="flex items-start justify-between gap-3 border-b px-3 py-2" role="alert">
            <ProblemText
              problem={trouble.problem}
              className={cn("py-1", !hasStopped && "text-foreground")}
            />
            <TryAgain variant="outline" onRetry={trouble.onRetry} onFailed={trouble.onFailed} />
          </div>
        )}
        <div className="grid grid-cols-[minmax(0,1fr)_auto] items-center gap-2 p-2 md:grid-cols-[minmax(0,1fr)_minmax(0,1.5fr)_minmax(0,1fr)] md:gap-4">
          <button
            type="button"
            className="focus-visible:ring-ring flex min-w-0 cursor-pointer items-center gap-3 rounded-lg text-left focus-visible:ring-2 focus-visible:outline-none"
            aria-label={`Open the player: ${song.title}`}
            onClick={props.onOpen}
          >
            <Artwork song={song} size={96} className="size-11 rounded-md" />
            <span className="flex min-w-0 flex-col gap-0.5">
              <span className="truncate text-sm font-medium">{song.title}</span>
              <span className="text-muted-foreground truncate text-xs" role="status">
                {music.added ?? songLine(song)}
              </span>
            </span>
          </button>
          <div className="flex items-center gap-1 md:flex-col md:gap-0">
            <div className="flex items-center gap-1">
              <Button
                type="button"
                variant="ghost"
                size="icon"
                className="hidden md:inline-flex"
                aria-label="Previous track"
                disabled={controls === undefined}
                onClick={controls?.previous}
              >
                <SkipBack className="fill-current" />
              </Button>
              <Button
                type="button"
                variant="ghost"
                size="icon"
                aria-label={isPaused ? "Play" : "Pause"}
                disabled={playback === undefined || hasStopped}
                onClick={playback?.togglePlay}
              >
                {controls === undefined || (controls.waiting && !hasStopped) ? (
                  <Spinner />
                ) : isPaused ? (
                  <Play className="fill-current" />
                ) : (
                  <Pause className="fill-current" />
                )}
              </Button>
              <Button
                type="button"
                variant="ghost"
                size="icon"
                aria-label="Next track"
                disabled={!hasNext}
                onClick={() => music.skip(1)}
              >
                <SkipForward className="fill-current" />
              </Button>
              <CloseButton onClick={music.stop} className="md:hidden" />
            </div>
            <div className="hidden w-full md:block">
              <SeekBar
                current={playback?.scrub ?? controls?.time.current ?? 0}
                duration={controls?.time.duration ?? Number.NaN}
                buffered={controls?.time.buffered ?? 0}
                onScrub={(seconds) => playback?.setScrub(seconds)}
                onCommit={(seconds) => playback?.seekTo(seconds)}
              />
            </div>
          </div>
          <div className="hidden items-center justify-end gap-1 md:flex">
            {playback === undefined ? null : <Loudness playback={playback} />}
            <CloseButton onClick={music.stop} />
          </div>
        </div>
        <span
          className="bg-primary absolute bottom-0 left-0 h-0.5 md:hidden"
          style={{ width: `${share(controls?.time) * 100}%` }}
          aria-hidden="true"
        />
      </div>
    </section>
  );
}

const CloseButton = (props: { readonly onClick: () => void; readonly className?: string }) => (
  <Button
    type="button"
    variant="ghost"
    size="icon"
    className={props.className}
    aria-label="Close player"
    onClick={props.onClick}
  >
    <X />
  </Button>
);

function Loudness({ playback }: { readonly playback: Playback }) {
  const { muted, level } = playback.volume;
  return (
    <>
      <Button
        type="button"
        variant="ghost"
        size="icon"
        aria-label={muted ? "Unmute" : "Mute"}
        onClick={playback.toggleMute}
      >
        {muted || level === 0 ? <VolumeX /> : <Volume2 />}
      </Button>
      <VolumeSlider level={level} muted={muted} onChange={playback.changeVolume} />
    </>
  );
}

type Panel = "None" | "Queue" | "Settings";

const roundButton =
  "inline-flex size-10 cursor-pointer items-center justify-center rounded-full text-white/90 transition-colors hover:bg-white/15 hover:text-white focus-visible:ring-2 focus-visible:ring-white/80 focus-visible:outline-none disabled:pointer-events-none disabled:opacity-40 aria-expanded:bg-white/15";

/** The whole window for what plays, dressed as the player of a film. */
function NowPlaying(props: FacesProps) {
  const { music, playing, controls, trouble } = props;
  const { song, queue } = playing;
  const playback = controls?.playback;
  const frame = useRef<HTMLElement>(null);
  const [panel, setPanel] = useState<Panel>("None");
  const toggle = (to: Panel) => setPanel((now) => (now === to ? "None" : to));
  const upNext = PlayQueue.upNext(queue);
  const isPaused = controls === undefined || controls.time.paused;
  const hasStopped = trouble?.hasStopped ?? false;
  usePlayerKeys({
    hidden: false,
    onUse: () => {},
    onPlayPause: () => playback?.togglePlay(),
    onSkip: (way) => playback?.skip(way === "Back" ? -Skip.seconds : Skip.seconds),
    onVolume: (way) => playback?.stepVolume(way),
    onJump: (to) => playback?.jump(to),
    onMute: () => playback?.toggleMute(),
    onFullscreen: () => {},
    onCaptions: () => false,
    onEscape: () => (panel === "None" ? props.onMinimize() : setPanel("None")),
  });
  usePlayerWheel(frame, (event) => playback?.scrollVolume(event) ?? false);
  const extras: ReactNode = (
    <>
      {upNext.length > 0 ? (
        <button
          type="button"
          className={roundButton}
          aria-label="Up Next"
          aria-expanded={panel === "Queue"}
          onClick={() => toggle("Queue")}
        >
          <ListMusic className="size-5" />
        </button>
      ) : null}
      {playback === undefined ? null : (
        <button
          type="button"
          className={roundButton}
          aria-label="Settings"
          aria-expanded={panel === "Settings"}
          onClick={() => toggle("Settings")}
        >
          <PlayerIcon name="settings" small />
        </button>
      )}
    </>
  );
  return (
    <section
      ref={frame}
      className="fixed inset-0 z-50 flex flex-col bg-black px-[max(1.5rem,env(safe-area-inset-left),env(safe-area-inset-right))] pt-[max(1.5rem,env(safe-area-inset-top))] pb-[max(0.875rem,env(safe-area-inset-bottom))] text-white select-none [container-type:size]"
      aria-label={`Now playing: ${song.title}`}
      data-media="audio"
    >
      <header className="grid grid-cols-[1fr_auto] items-start gap-4">
        <div className="min-w-0 max-w-4xl">
          <h1 className="line-clamp-2 text-2xl font-bold md:text-3xl">{song.title}</h1>
          <p className="mt-2 line-clamp-1 text-lg text-white/90">{songLine(song)}</p>
        </div>
        {/* Pulled out alike on both sides, so this sits as far from the top as from the right. */}
        <div className="-mt-2.5 -mr-2.5 flex items-center gap-1">
          <span className="contents sm:hidden">{extras}</span>
          <button
            type="button"
            className={roundButton}
            aria-label="Minimize player"
            onClick={props.onMinimize}
          >
            <ChevronDown className="size-5" />
          </button>
        </div>
      </header>
      <div className="flex min-h-0 flex-1 items-center justify-center py-6">
        <Artwork
          song={song}
          size={640}
          className="aspect-square max-h-full w-full max-w-80 rounded-2xl shadow-2xl ring-1 ring-white/10"
        />
      </div>
      <div className="relative flex flex-col gap-3">
        {panel === "Settings" && playback !== undefined ? (
          <PlayerSettings
            className="right-0 bottom-full mb-3 origin-bottom-right md:right-0"
            groups={[
              {
                id: "speed",
                label: "Playback Speed",
                choices: rates.map((rate) => ({
                  id: String(rate),
                  label: rate === 1 ? "Normal" : `${rate}×`,
                })),
                selected: String(playback.rate),
                onSelect: (id) => playback.setRate(Number(id)),
              },
            ]}
          />
        ) : null}
        {panel === "Queue" && upNext.length > 0 ? (
          <Queue songs={upNext} onPlay={music.jump} onRemove={music.remove} />
        ) : null}
        {trouble === undefined ? null : <Trouble {...trouble} />}
        <SeekBar
          current={playback?.scrub ?? controls?.time.current ?? 0}
          duration={controls?.time.duration ?? Number.NaN}
          buffered={controls?.time.buffered ?? 0}
          onScrub={(seconds) => playback?.setScrub(seconds)}
          onCommit={(seconds) => playback?.seekTo(seconds)}
        />
        <div className="grid grid-cols-[1fr_auto_1fr] items-center gap-2">
          <div />
          <div className="flex items-center justify-center gap-2">
            <button
              type="button"
              className={roundButton}
              aria-label="Previous track"
              disabled={controls === undefined}
              onClick={controls?.previous}
            >
              <SkipBack className="size-5 fill-current" />
            </button>
            <button
              type="button"
              className={roundButton}
              aria-label={`Skip back ${Skip.seconds} seconds`}
              disabled={playback === undefined}
              onClick={() => playback?.skip(-Skip.seconds)}
            >
              <PlayerIcon name="skipBack" />
            </button>
            <button
              type="button"
              className={roundButton}
              aria-label={isPaused ? "Play" : "Pause"}
              disabled={playback === undefined || hasStopped}
              onClick={playback?.togglePlay}
            >
              {controls === undefined || (controls.waiting && !hasStopped) ? (
                <Spinner className="size-6" />
              ) : (
                <PlayerIcon name={isPaused ? "play" : "pause"} className="size-6" />
              )}
            </button>
            <button
              type="button"
              className={roundButton}
              aria-label={`Skip forward ${Skip.seconds} seconds`}
              disabled={playback === undefined}
              onClick={() => playback?.skip(Skip.seconds)}
            >
              <PlayerIcon name="skipForward" />
            </button>
            <button
              type="button"
              className={roundButton}
              aria-label="Next track"
              disabled={upNext.length === 0}
              onClick={() => music.skip(1)}
            >
              <SkipForward className="size-5 fill-current" />
            </button>
          </div>
          <div className="-mr-2.5 hidden items-center justify-end gap-1.5 sm:flex">
            {playback === undefined ? null : (
              <>
                <button
                  type="button"
                  className={roundButton}
                  aria-label={playback.volume.muted ? "Unmute" : "Mute"}
                  onClick={playback.toggleMute}
                >
                  <PlayerIcon
                    name={
                      playback.volume.muted || playback.volume.level === 0 ? "volumeOff" : "volume"
                    }
                    small
                  />
                </button>
                <VolumeSlider
                  level={playback.volume.level}
                  muted={playback.volume.muted}
                  onChange={playback.changeVolume}
                />
              </>
            )}
            {extras}
          </div>
        </div>
      </div>
    </section>
  );
}

function Queue(props: {
  readonly songs: readonly MediaItem[];
  readonly onPlay: (place: number) => void;
  readonly onRemove: (place: number) => void;
}) {
  return (
    <div
      data-player-panel=""
      className="animate-in fade-in-0 zoom-in-95 absolute right-0 bottom-full z-20 mb-3 flex max-h-[60cqh] w-96 max-w-full origin-bottom-right flex-col overflow-hidden rounded-xl border border-white/15 bg-black/85 text-white shadow-2xl backdrop-blur-xl duration-150"
      role="dialog"
      aria-label="Up Next"
    >
      <h2 className="px-4 pt-3 pb-2 text-sm font-semibold">Up Next</h2>
      <ol className="overflow-y-auto p-1.5 pt-0">
        {props.songs.map((song, place) => (
          // A song can be in the queue twice, so its place is part of what it is.
          <li key={`${place}-${song.ratingKey}`} className="flex items-center gap-1">
            <button
              type="button"
              className="flex min-w-0 flex-1 cursor-pointer items-center gap-3 rounded-md px-2.5 py-2 text-left hover:bg-white/10 focus-visible:bg-white/10 focus-visible:outline-none"
              aria-label={`Play ${song.title}`}
              onClick={() => props.onPlay(place)}
            >
              <span className="flex min-w-0 flex-1 flex-col">
                <span className="truncate text-sm">{song.title}</span>
                <span className="truncate text-xs text-white/60">{songLine(song)}</span>
              </span>
              {song.duration === undefined ? null : (
                <span className="font-mono text-xs text-white/60 tabular-nums">
                  {clock(song.duration / 1000)}
                </span>
              )}
            </button>
            <button
              type="button"
              className={cn(roundButton, "size-8 shrink-0")}
              aria-label={`Remove ${song.title} from the queue`}
              onClick={() => props.onRemove(place)}
            >
              <PlayerIcon name="close" small />
            </button>
          </li>
        ))}
      </ol>
    </div>
  );
}
