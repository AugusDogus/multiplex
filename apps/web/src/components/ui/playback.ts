/** What the player's media element is doing, and what can be done to it. */
import { type RefObject, type SyntheticEvent, useEffect, useRef, useState } from "react";
import { Storage } from "~/app/storage";
import type { PlaybackIntent } from "../../client/playback";
import { BufferReadiness, type MediaActivity } from "../../client/syncplay/readiness";
import type { Jump } from "./playerKeys";
import { useStream } from "./playerStream";
import { type SyncCommand, useFollower } from "./playerSync";
import { unplayable } from "./playerTrouble";
import { SeekRange } from "./seekRange";
import { StreamCut, type StreamLoss } from "./streamLoss";
import { Volume } from "./volume";

/** How long the "+ 10" of a skip stays, and how soon another one adds to it. */
const skipShownMs = 2_200;
const skipAddsMs = 1_400;

/** Near the end a drag stops short of it, since the end starts what comes next. */
const beforeEndSeconds = 0.5;

/** A picture that stands still this long has the server looked at, and then again and again. */
const stuckMs = 2_500;

/** A skip just made. `turn` is another number for every one. */
export type Skipped = { readonly seconds: number; readonly atMs: number; readonly turn: number };

export const Skipped = {
  next: (last: Skipped | null, seconds: number, atMs: number): Skipped => ({
    seconds:
      last !== null &&
      atMs - last.atMs <= skipAddsMs &&
      Math.sign(last.seconds) === Math.sign(seconds)
        ? last.seconds + seconds
        : seconds,
    atMs,
    turn: (last?.turn ?? 0) + 1,
  }),
} as const;

/**
 * Whether the picture may follow a drag to `seconds`. A file is read from any place. A stream that
 * the server makes would have to start again there, so it moves only through what is here already.
 */
export const canFollow = (
  kind: PlaybackIntent["kind"] | undefined,
  buffered: Pick<TimeRanges, "length" | "start" | "end">,
  seconds: number,
) =>
  kind === "Direct" ||
  Array.from({ length: buffered.length }).some(
    (_, i) => buffered.start(i) <= seconds && seconds < buffered.end(i),
  );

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

type Clock = {
  readonly current: number;
  readonly duration: number;
  readonly buffered: number;
  readonly paused: boolean;
};

function bufferedEnd(el: HTMLMediaElement) {
  const t = el.currentTime;
  for (let i = 0; i < el.buffered.length; i++)
    if (el.buffered.start(i) <= t && t <= el.buffered.end(i)) return el.buffered.end(i);
  return 0;
}

export const isLive = (intent: PlaybackIntent) => intent.kind === "Hls" && intent.live;

export function usePlayback(
  media: RefObject<HTMLMediaElement | null>,
  options: {
    /** Absent while the server still makes the stream. */
    readonly intent: PlaybackIntent | undefined;
    /** Whether a channel plays. */
    readonly live?: boolean;
    /** Names what plays: a stream of the same title goes on where the one before it stood. */
    readonly title: string;
    readonly startAtSeconds: number;
    readonly autoplay: boolean;
    /** What a Watch Together room says to do. It decides over `autoplay`. */
    readonly command: SyncCommand | undefined;
    /** Whether the viewer may choose a speed. */
    readonly speedAllowed: boolean;
    /** The speed it starts at, where the viewer may choose one. */
    readonly startRate?: () => number;
    /** Whether the picture may follow the seek bar while it is dragged. Never in a room. */
    readonly followsDrag?: boolean;
    readonly onSeek: (positionMs: number) => void;
    readonly onPlayPause: (paused: boolean, positionMs: number) => void;
    readonly onSample: ((sample: PlaybackSample) => void) | undefined;
    /** How long the title is, as the server lists it: a stream can end before that. */
    readonly lengthSeconds: number | undefined;
    /** The stream broke off. Returns whether something is done about it. */
    readonly onStreamLost: ((loss: StreamLoss) => boolean) | undefined;
    /** The server has sent something that plays. */
    readonly onStreamFlows: (() => void) | undefined;
    /** What it sent can be played now. Told before `onReadiness`. */
    readonly onStreamRuns: (() => void) | undefined;
    readonly onReadiness: ((ready: boolean) => void) | undefined;
  },
) {
  const { intent, startAtSeconds, autoplay, command, speedAllowed } = options;
  const live = intent === undefined ? options.live === true : isLive(intent);
  const [time, setTime] = useState<Clock>({ current: 0, duration: 0, buffered: 0, paused: true });
  /** Which ways a live stream can skip from here. */
  const [skips, setSkips] = useState(SeekRange.skips(undefined, 0));
  /** Where the seek bar is being dragged to. */
  const [scrub, setScrub] = useState<number | null>(null);
  /** The same, for the events of the media element, where the picture follows it. */
  const dragged = useRef<number | null>(null);
  const [volume, setVolume] = useState<Volume>(Storage.sound);
  const [waiting, setWaiting] = useState(true);
  const [seeking, setSeeking] = useState(false);
  /** The title of the last stream that opened, so it is one this browser can play. */
  const opened = useRef<string>(undefined);
  const hasOpened = () => opened.current === options.title;
  const [ended, setEnded] = useState(false);
  /**
   * Whether the viewer wants it to play, while the element does not say so: it counts what broke off
   * or ended as paused.
   */
  const held = useRef<"Plays" | "Paused">(undefined);
  const wasPlaying = useRef(false);
  /** The stream broke off for good, so that nothing of it is left. */
  function hold(wanted: "Plays" | "Paused") {
    held.current ??= wanted;
    const isPaused = held.current === "Paused";
    setTime((shown) => ({ ...shown, paused: isPaused }));
    setWaiting(true);
    options.onReadiness?.(false);
  }
  const [rate, setRate] = useState(options.startRate ?? 1);
  /** The skip just made, shown over the picture for a moment. */
  const [skipped, setSkipped] = useState<Skipped | null>(null);

  // As loud as the player before it, before anything sounds.
  useEffect(() => {
    const el = media.current;
    if (!el) return;
    const sound = Storage.sound();
    el.volume = sound.level;
    el.muted = sound.muted;
  }, []);
  useEffect(() => {
    if (media.current) setEnded(false);
  }, [intent, startAtSeconds, autoplay]);
  const stream = useStream(
    media,
    { intent, startAtSeconds, autoplay },
    {
      isLed: () => command !== undefined,
      isHeld: () => held.current === "Paused",
      onLost: options.onStreamLost,
      onFlows: options.onStreamFlows,
    },
  );
  const follower = useFollower(media, command, stream.setBlocked);
  useEffect(() => {
    const el = media.current;
    if (el && speedAllowed) el.playbackRate = rate;
  }, [rate, speedAllowed]);

  const range = (el: HTMLMediaElement) =>
    live
      ? SeekRange.live(el.seekable, stream.liveEdge.current?.()?.atSeconds)
      : SeekRange.recorded(el.duration);
  const skipsFrom = (el: HTMLMediaElement) =>
    SeekRange.skips(range(el), el.currentTime, stream.liveEdge.current?.()?.segmentSeconds);

  const sync = () => {
    const el = media.current;
    if (!el) return;
    setSkips(skipsFrom(el));
    const next = {
      current: el.currentTime,
      duration: el.duration,
      buffered: bufferedEnd(el),
      paused: el.paused,
    };
    const isOpen = el.readyState >= HTMLMediaElement.HAVE_METADATA;
    // Until a stream started again opens, the bar stays where the title goes on.
    setTime((shown) =>
      isOpen || !hasOpened() || !(shown.duration > 0)
        ? next
        : { ...next, current: startAtSeconds, duration: shown.duration },
    );
  };
  const syncVolume = () => {
    const el = media.current;
    if (el) setVolume({ level: el.volume, muted: el.muted });
  };

  const sample = (kind: PlaybackSample["kind"]) => {
    const el = media.current;
    // The server hears of the place a drag ends at, not of every one it passes.
    if (dragged.current !== null) return;
    // Before a new stream has loaded, the element still tells of the one it had.
    if (el && el.readyState >= HTMLMediaElement.HAVE_METADATA)
      options.onSample?.({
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
        newest: stream.liveEdge.current === undefined || !skipsFrom(el).forward,
      });
  };

  const activity = useRef<MediaActivity>(BufferReadiness.loading);
  const readiness = (change: Partial<MediaActivity> = {}) => {
    activity.current = { ...activity.current, ...change };
    const el = media.current;
    if (el)
      options.onReadiness?.(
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

  function togglePlay() {
    const el = media.current;
    if (!el || intent === undefined) return;
    if (held.current !== undefined) {
      // Nothing is there to play, and playing what has ended would start it over.
      const isPaused = held.current === "Plays";
      held.current = isPaused ? "Paused" : "Plays";
      setTime((shown) => ({ ...shown, paused: isPaused }));
      return options.onPlayPause(isPaused, el.currentTime * 1000);
    }
    const paused = !el.paused;
    if (paused) el.pause();
    else
      el.play().then(
        () => stream.setBlocked(false),
        () => stream.setBlocked(true),
      );
    options.onPlayPause(paused, el.currentTime * 1000);
  }

  /** Moves the picture to where the bar is dragged, one step at a time. */
  function follow() {
    const el = media.current;
    const to = dragged.current;
    if (!el || to === null || !options.followsDrag || el.seeking) return;
    const target = Math.min(to, el.duration - beforeEndSeconds);
    if (!(target >= 0) || Math.abs(target - el.currentTime) < 0.1) return;
    if (canFollow(intent?.kind, el.buffered, target)) el.currentTime = target;
  }

  function dragTo(seconds: number) {
    setScrub(seconds);
    if (options.followsDrag) dragged.current = seconds;
    follow();
  }

  function seekTo(seconds: number) {
    dragged.current = null;
    setScrub(null);
    const el = media.current;
    const reach = el ? range(el) : undefined;
    if (!el || reach === undefined) return;
    const target = Math.min(reach.end, Math.max(reach.start, seconds));
    el.currentTime = target;
    // Hold the fill at the target until the element reports it, so it never snaps back.
    setTime((t) => ({ ...t, current: target }));
    if (!live) options.onSeek(target * 1000);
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
    const atMs = Date.now();
    setSkipped((last) => Skipped.next(last, seconds, atMs));
    clearTimeout(skipTimer.current);
    skipTimer.current = setTimeout(() => setSkipped(null), skipShownMs);
  };

  /** Goes where a key asks to. */
  function jump(to: Jump) {
    const el = media.current;
    if (to.kind === "By") skip(to.seconds);
    // A channel has no start and no end to count from.
    else if (el && !live && el.duration > 0) seekTo(to.fraction * el.duration);
  }

  function toggleMute() {
    const el = media.current;
    if (!el) return;
    // Turned all the way down and remembered so, it would stay silent.
    if (el.muted && el.volume === 0) el.volume = Volume.unmuted;
    el.muted = !el.muted;
  }

  function changeVolume(level: number) {
    const el = media.current;
    if (!el) return;
    el.volume = level;
    el.muted = level === 0;
  }

  /** For the media element. */
  const events = {
    onLoadedMetadata: (event: SyntheticEvent<HTMLMediaElement>) => {
      held.current = undefined;
      opened.current = options.title;
      if (speedAllowed) event.currentTarget.playbackRate = rate;
      follower.apply(command);
      sync();
      syncVolume();
      readiness();
    },
    onTimeUpdate: () => {
      // More can come just before the last of it has played, and then it never stopped to wait.
      const state = media.current?.readyState ?? 0;
      if (state >= HTMLMediaElement.HAVE_FUTURE_DATA) options.onStreamRuns?.();
      sync();
      sample("Tick");
    },
    onDurationChange: sync,
    onProgress: () => {
      sync();
      follower.loaded();
      readiness({ stalled: false });
    },
    onPlay: () => {
      wasPlaying.current = true;
      sync();
      sample("Tick");
    },
    onPause: () => {
      const el = media.current;
      // Also when it ends or breaks off, which the viewer has no part in.
      if (el && el.error === null && !el.ended) wasPlaying.current = false;
      sync();
      sample("Tick");
    },
    onVolumeChange: (event: SyntheticEvent<HTMLMediaElement>) => {
      syncVolume();
      const { volume: level, muted } = event.currentTarget;
      Storage.saveSound({ level, muted });
    },
    onLoadStart: () => {
      sync();
      setSeeking(false);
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
      options.onStreamRuns?.();
      setWaiting(false);
      follower.loaded();
      readiness({ waiting: false, stalled: false });
    },
    onCanPlayThrough: () => readiness({ waiting: false, stalled: false }),
    onSeeking: () => {
      setSeeking(true);
      follower.seeking();
      readiness({ seeking: true });
    },
    onSeeked: () => {
      setSeeking(false);
      setWaiting(false);
      follower.loaded();
      sample("Seeked");
      follow();
      readiness({ seeking: false });
    },
    onPlaying: () => {
      setWaiting(false);
      follower.loaded();
      setEnded(false);
      sync();
      readiness({ waiting: false, stalled: false });
    },
    onEnded: () => {
      const end = media.current?.currentTime ?? 0;
      if (
        !live &&
        StreamCut.is(end, options.lengthSeconds) &&
        options.onStreamLost?.({
          kind: "CutShort",
          isFatal: true,
          problem: { text: "Playback stopped because the server sent only a part of this." },
        })
      ) {
        return hold("Plays");
      }
      sync();
      sample("Tick");
      setEnded(true);
    },
    onError: () => {
      if (intent === undefined) return;
      const error = media.current?.error ?? undefined;
      const { problem, isGone } = unplayable(error, hasOpened(), intent.media);
      // A browser that plays HLS itself names no status, so its first failure may be a dropped
      // session. A file can break off before it has begun, when something else of the viewer's
      // stops. `onStreamLost` refuses when the reopened stream fails too.
      const kind =
        intent.kind === "Direct"
          ? hasOpened()
            ? isGone
              ? "Unanswered"
              : undefined
            : "Dropped"
          : intent.engine === "native" && !intent.live
            ? "Unanswered"
            : undefined;
      if (kind !== undefined && options.onStreamLost?.({ kind, isFatal: true, problem }))
        return hold(hasOpened() && !wasPlaying.current ? "Paused" : "Plays");
      setWaiting(false);
      stream.setFailure(problem);
      // The element has nothing playable left until a new stream loads.
      options.onReadiness?.(false);
    },
  };

  const isStuck = (waiting || seeking) && stream.failure === null && !stream.blocked;
  const lookAtServer = useRef(() => {});
  lookAtServer.current = () =>
    void options.onStreamLost?.({
      kind: "Stuck",
      isFatal: false,
      problem: { text: "Playback stopped because the server no longer answers." },
      ...stream.loading.current,
    });
  const isWaitingForServer = isStuck && intent !== undefined && !live;
  useEffect(() => {
    if (!isWaitingForServer) return;
    const timer = setInterval(() => lookAtServer.current(), stuckMs);
    return () => clearInterval(timer);
  }, [isWaitingForServer]);

  return {
    live,
    time,
    skips,
    skipped,
    scrub,
    setScrub,
    dragTo,
    volume,
    waiting,
    ended,
    rate,
    setRate,
    /** Plays at another speed for as long as the picture is held down; `null` ends it. */
    holdRate: (pace: number | null) => {
      const el = media.current;
      if (el) el.playbackRate = pace ?? rate;
    },
    /** Where a stream opened now would have to go on. */
    positionMs: () => {
      const el = media.current;
      if (!el) return undefined;
      // A stream that never opened is still on its way to where it starts.
      const isOnItsWay = el.readyState < HTMLMediaElement.HAVE_METADATA && el.currentTime === 0;
      return (isOnItsWay ? startAtSeconds : el.currentTime) * 1000;
    },
    /** Where the picture really is, for a room. One that broke off is nowhere, and has no say in it. */
    measuredPositionMs: () => {
      const el = media.current;
      return el && held.current === undefined && el.error === null
        ? BufferReadiness.measuredPositionMs(el)
        : undefined;
    },
    /** Whether it plays, or would if the server sent the rest. */
    playing: () => {
      const el = media.current;
      if (!el) return undefined;
      if (held.current !== undefined) return held.current === "Plays";
      // One that has not opened yet does what it was opened for.
      return el.readyState < HTMLMediaElement.HAVE_METADATA ? autoplay : !el.paused;
    },
    /** How much is loaded after this moment; without end when that is all there is. */
    leftSeconds: () => {
      const el = media.current;
      if (!el || el.error !== null || held.current !== undefined) return 0;
      const end = bufferedEnd(el);
      return end > 0 && el.duration - end < 1 ? Infinity : Math.max(0, end - el.currentTime);
    },
    /** Whether there is no picture for this moment: it loads, or the server does not send it. */
    isStuck,
    failure: stream.failure,
    fail: stream.setFailure,
    blocked: stream.blocked,
    togglePlay,
    seekTo,
    skip,
    jump,
    toggleMute,
    changeVolume,
    /** One press of a volume key. */
    stepVolume: (way: "Up" | "Down") => {
      const el = media.current;
      if (el) changeVolume(Volume.stepped({ level: el.volume, muted: el.muted }, way));
    },
    /** Turns the volume with the wheel; answers whether there is anything to turn. */
    scrollVolume: (event: WheelEvent) => {
      const el = media.current;
      if (!el) return false;
      changeVolume(Volume.scrolled({ level: el.volume, muted: el.muted }, event));
      return true;
    },
    events,
  };
}
