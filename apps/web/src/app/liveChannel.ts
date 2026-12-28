import { Effect, Result } from "effect";
import { useEffect, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import { type ChannelGuide, Guide } from "../client/guide";
import type { WebClient } from "../client/index";
import type { Channel, TimelineState, TunedSession } from "../client/library";
import type { LiveProgress, PlaybackSample } from "../components/ui";
import { clock } from "../components/ui/Scrubber";
import { type Described, Problem } from "../client/problem";
import { runResult } from "./run";
import { StreamRecovery } from "./streamRecovery";
import { TranscodeSessions } from "./transcodeSessions";

/** The channel a player shows, and the session that holds its tuner. */
export type LiveChannel = { readonly channel: Channel; readonly tuned?: TunedSession };

const reportEveryMs = 10_000;
const guideAgeMs = 5 * 60_000;
/** Every stream runs a little behind its server; only a pause or a skip puts it this far back. */
const pausedBehindMs = 60_000;

/** Where a player is in the broadcast: `behindMs` before `atMs`, and staying there while paused. */
export type BroadcastPoint = {
  readonly atMs: number;
  readonly behindMs: number;
  readonly paused: boolean;
  /** Whether this is as close to live as the player gets. */
  readonly newest: boolean;
};

export const LiveView = {
  /** The moment of the broadcast on screen at `nowMs`. */
  moment: (point: BroadcastPoint | undefined, nowMs: number) =>
    point === undefined ? nowMs : (point.paused ? point.atMs : nowMs) - point.behindMs,

  /**
   * The title block and progress of `channel`. The guide's own times decide: the tuned session
   * names what was on when it opened, in a window of its own.
   */
  of: (
    channel: Channel,
    guide: ChannelGuide | undefined,
    momentMs: number,
    nowMs: number,
    newest = true,
  ) => {
    const name = channel.vcn === undefined ? channel.title : `${channel.vcn} ${channel.title}`;
    const program = Guide.airing(guide?.programs ?? [], momentMs);
    const progress = program && Guide.progress(program, momentMs);
    const behindMs = nowMs - momentMs;
    const live: LiveProgress = {
      label:
        !newest || behindMs > pausedBehindMs ? `${clock(behindMs / 1000)} behind live` : "Live",
      ...(progress ? { fraction: progress.fraction, left: clock(progress.leftMs / 1000) } : {}),
    };
    return {
      title: program?.title ?? name,
      ...(program?.episode === undefined
        ? {}
        : {
            detail: {
              text: program.episode,
              ...(program.code === undefined ? {} : { code: program.code }),
            },
          }),
      meta: program === undefined ? [] : [name],
      live,
    };
  },
} as const;

const report = (tuned: TunedSession, state: TimelineState, timeMs: number, durationMs: number) => ({
  ratingKey: tuned.ratingKey,
  key: tuned.key,
  state,
  timeMs,
  // Plex takes no report without a duration.
  durationMs: Math.max(1, durationMs),
  sessionIdentifier: tuned.id,
});

/** Hands the tuner of `tuned` back, which Plex otherwise holds for minutes. */
export function release(
  client: WebClient,
  server: VerifiedServer,
  tuned: TunedSession,
  options: { readonly keepalive: boolean } = { keepalive: false },
) {
  const stopped = report(tuned, "stopped", 0, 1);
  // Nobody is left to read the outcome, and Plex frees the tuner by itself in the end.
  if (options.keepalive) void client.timelineOnExit(server, stopped);
  else void runResult(client.timeline(server, stopped));
}

/**
 * Everything a player adds for a channel: what is on and how long is left, reports that keep the
 * tuner while it is watched and free it after, and one more tune when the stream is lost.
 */
export function useLiveChannel(args: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly live: LiveChannel | undefined;
  /** Tunes the channel again under the name it has, and plays it. */
  readonly onRetune: (live: LiveChannel) => Promise<Problem | undefined>;
  readonly onError: (problem: Problem) => void;
}) {
  const { client, server, live } = args;
  const channel = live?.channel;
  const tuned = live?.tuned;
  const latest = useRef(args);
  latest.current = args;
  const [guide, setGuide] = useState<ChannelGuide | undefined>(undefined);
  const [now, setNow] = useState(Date.now);
  const [point, setPoint] = useState<BroadcastPoint | undefined>(undefined);
  const [recovery] = useState(StreamRecovery.make);
  const [tuners] = useState(() =>
    TranscodeSessions.make<TunedSession>((session, options) =>
      release(latest.current.client, latest.current.server, session, options),
    ),
  );

  const watching = channel !== undefined;
  useEffect(() => {
    if (!watching) return;
    const timer = window.setInterval(() => setNow(Date.now()), 1000);
    return () => window.clearInterval(timer);
  }, [watching]);

  const age = Math.floor(now / guideAgeMs);
  useEffect(() => {
    if (channel === undefined) return;
    let cancelled = false;
    void runResult(client.guide(server, [channel], Guide.window(Date.now()))).then((result) => {
      // A guide that cannot be read costs the time left, not the channel.
      if (!cancelled && Result.isSuccess(result)) setGuide(result.success[0]);
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, channel, age]);

  const moment = LiveView.moment(point, now);
  const timing = useRef({ timeMs: 0, durationMs: 1, paused: false });
  const program = Guide.airing(guide?.programs ?? [], moment);
  timing.current = {
    timeMs: program === undefined ? 0 : moment - program.beginsAtMs,
    durationMs: program === undefined ? 1 : program.endsAtMs - program.beginsAtMs,
    paused: point?.paused ?? false,
  };

  useEffect(() => {
    if (tuned === undefined) return;
    tuners.attach(tuned);
    const tell = () => {
      const { timeMs, durationMs, paused } = timing.current;
      void runResult(
        client.timeline(server, report(tuned, paused ? "paused" : "playing", timeMs, durationMs)),
      );
    };
    tell();
    const timer = window.setInterval(tell, reportEveryMs);
    return () => {
      window.clearInterval(timer);
      tuners.detach(tuned);
    };
  }, [client, server, tuned, tuners]);

  const retune = () => {
    const current = latest.current;
    if (current.live === undefined || !recovery.reopens()) return false;
    void current.onRetune(current.live).then((failure) => {
      if (failure !== undefined) current.onError(failure);
    });
    return true;
  };
  const restore = useRef(retune);
  restore.current = retune;
  useEffect(() => TranscodeSessions.onPageExit(window, tuners, () => restore.current()), [tuners]);

  if (channel === undefined) return undefined;
  return {
    view: LiveView.of(channel, guide, moment, now, point?.newest),
    onSample: (sample: PlaybackSample) =>
      setPoint({
        atMs: Date.now(),
        behindMs: sample.behindLiveMs,
        paused: sample.paused,
        newest: sample.newest,
      }),
    onStreamLost: retune,
  };
}

/** Tunes `live` again under the name it has, or says why not. */
export const retuned = <A, E extends Described>(
  client: WebClient,
  server: VerifiedServer,
  live: LiveChannel,
  prepare: (stream: Effect.Success<ReturnType<WebClient["liveStream"]>>) => Effect.Effect<A, E>,
) =>
  runResult(
    client
      .liveStream(server, live.channel, live.tuned === undefined ? {} : { id: live.tuned.id })
      .pipe(Effect.flatMap(prepare)),
  ).then((result): Result.Result<A, Problem> =>
    Result.isSuccess(result)
      ? Result.succeed(result.success)
      : Result.fail(Problem.of(result.failure, { before: `${live.channel.title} stopped.` })),
  );
