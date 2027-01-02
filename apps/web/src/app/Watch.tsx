import { Effect, Result } from "effect";
import {
  type ReactNode,
  type RefObject,
  useCallback,
  useEffect,
  useMemo,
  useRef,
  useState,
} from "react";
import type { Session } from "../client/auth";
import { browserMediaEnvironment } from "../client/browser";
import { Facts } from "../client/facts";
import { Format } from "../client/format";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { type Channel, Library, type LiveStream, type MediaItem } from "../client/library";
import { type PlaybackIntent, Quality, type TrackDelivery } from "../client/playback";
import { Preferences } from "../client/playbackPreferences";
import { type Described, Problem } from "../client/problem";
import {
  Progress,
  type ProgressEvent,
  type ProgressReport,
  type ProgressState,
} from "../client/progress";
import { Farewells } from "../client/farewells";
import { Markers, Streams } from "../client/streams";
import { type SubtitlePlan, Subtitles } from "../client/subtitles";
import { NextRoom } from "../client/nextRoom";
import { ReadyPublisher } from "../client/syncplay/readiness";
import { Arbiter } from "../client/syncplay/arbiter";
import type { SyncPlaySession } from "../client/syncplay/session";
import type { Room as RoomData } from "../client/together";
import { Button } from "../components/ui/button";
import { ProblemDetails } from "../components/ui/problem";
import {
  Dialog,
  DialogDescription,
  DialogHeader,
  DialogPanel,
  DialogPopup,
  DialogTitle,
} from "../components/ui/dialog";
import { cn } from "../lib/utils";
import type { GoesOn, PlayerStage } from "./page";
import type { Here } from "./roomHere";
import { itemPosterThumb } from "./itemPictures";
import {
  type Flow,
  type CopyOutcome,
  People,
  type PlaybackSample,
  Room,
  RoomPanel,
  type SettingsGroup,
  type SkipPrompt,
  StartRoomPanel,
  type TextTrackSource,
  Transport,
  type TransportHandle,
} from "../components/ui";
import {
  type Follows,
  isGoingOn,
  type OpenNext,
  upNextPrompt,
  useAutoPlay,
  useGoingOn,
  useNextEpisode,
} from "./goingOn";
import { type LiveChannel, release, retuned, useLiveChannel } from "./liveChannel";
import { Spinner } from "./Loading";
import { onPageExit } from "./pageExit";
import { canWatchTogether } from "./Home";
import { InviteFriends, InviteHere } from "./People";
import { usePictures } from "./pictures";
import { RoomNewsLine, useRoomNews } from "./RoomNewsLine";
import { Route } from "./router";
import { preloadEngine } from "./preloadEngine";
import { UnsentPlaces } from "./unsentPlaces";
import { runCancellable, runResult } from "./run";
import { useServerImage } from "./serverImages";
import { Storage } from "./storage";
import type { Interruption, StreamLoss } from "../components/ui/streamLoss";
import type { Reachability } from "./serverWatch";
import { Standstill } from "../client/syncplay/standstill";
import { useStreamRecovery } from "./streamRecovery";
import { StreamPair, type TrackSelection } from "./trackSelection";
import { type Replan, TrackSwitch } from "./trackSwitch";
import { TranscodeSessions } from "./transcodeSessions";
import { useRoomSteps } from "./roomSteps";
import { type Notices, useNotice } from "./useNotice";
import { useRoom } from "./useRoom";

/** The viewer's quality ceiling and track delivery; changing either re-plans playback. */
type Prefs = {
  readonly quality: Quality;
  /** The viewer picked the quality in the player, so it also holds for what follows by itself. */
  readonly qualityPicked?: true;
  readonly tracks: TrackDelivery;
};

export type Planned = {
  readonly item: MediaItem;
  readonly intent: PlaybackIntent;
  /** What the intent was planned with, so a later choice changes only what it must. */
  readonly prefs: Prefs;
  /** The tracks the server has selected, when it was not told of the ones that play. */
  readonly onServer?: StreamPair;
  /** Set when a channel plays rather than something from a library. */
  readonly live?: LiveChannel;
};

/** Mutable hook the SyncPlay session reads to measure real player drift. */
export type PositionProbe = { current: () => number | undefined };

/** Where a replacement stream starts, and whether it plays or stays paused as the old one was. */
export type Resume = { readonly atSeconds: number; readonly autoplay: boolean };

/** Captured as a re-plan swaps streams, so a paused viewer stays paused at the same spot. */
const resumeFrom = (handle: RefObject<TransportHandle | null>): Resume => ({
  atSeconds: (handle.current?.positionMs() ?? 0) / 1000,
  autoplay: handle.current?.playing() ?? true,
});

/**
 * Start how Plex says: a selected embedded subtitle is burned in over HLS. External SRT/ASS/VTT
 * subtitles need nothing here (rendered client-side).
 */
const initialPrefs = (item: MediaItem, quality: Quality = Quality.original): Prefs => ({
  quality,
  tracks: Subtitles.delivery(Subtitles.plan(Streams.selectedSubtitle(item)), false),
});

const viewport = () => ({
  width: window.innerWidth * devicePixelRatio,
  height: window.innerHeight * devicePixelRatio,
});

function planFor(
  client: WebClient,
  server: VerifiedServer,
  item: MediaItem,
  prefs: Prefs,
  /**
   * Where playback will start. The stream still covers the whole item; the server only prepares it
   * from here, instead of from 0 and then again from where the player seeks to.
   */
  atSeconds: number,
  tunedId?: string,
  beforeStream: ReturnType<WebClient["selectStreams"]> | Effect.Effect<void> = Effect.void,
) {
  return client.plan(
    server,
    item,
    browserMediaEnvironment(),
    {
      offsetSeconds: atSeconds,
      viewport: viewport(),
      quality: prefs.quality,
      tracks: prefs.tracks,
      ...(tunedId === undefined ? {} : { tunedId }),
    },
    beforeStream,
  );
}

/**
 * Plans a video with the quality and tracks from the Playback settings, or as Plex has it when the
 * server cannot do that. The settings themselves never leave this browser. The server hears of the
 * tracks only when it makes the stream, as it does of a pick in the player.
 */
function planPreferred(
  client: WebClient,
  server: VerifiedServer,
  loaded: MediaItem,
  picked: Quality | undefined,
  atSeconds: number,
) {
  const settings = Storage.playback();
  const quality = picked ?? Preferences.quality(settings, server);
  const partId = Streams.partId(loaded);
  const item =
    partId !== undefined && Storage.hasChosenTracks(server.machineIdentifier, partId)
      ? loaded
      : Preferences.select(loaded, settings, Preferences.tagOfCode(navigator.language));
  const prefs: Prefs = {
    ...initialPrefs(item, quality),
    ...(picked === undefined ? {} : { qualityPicked: true }),
  };
  const asPlexHasIt = Effect.suspend(() => {
    const plain = initialPrefs(loaded);
    return planFor(client, server, loaded, plain, atSeconds).pipe(
      Effect.map((intent): Planned => ({ item: loaded, intent, prefs: plain })),
    );
  });
  if (item === loaded && quality.kind === "Original") return asPlexHasIt;
  const save =
    item === loaded || partId === undefined
      ? Effect.void
      : client.selectStreams(server, partId, StreamPair.of(item));
  return planFor(client, server, item, prefs, atSeconds, undefined, save).pipe(
    Effect.map((intent): Planned => ({
      item,
      intent,
      prefs,
      ...(item === loaded || intent.kind === "Hls" ? {} : { onServer: StreamPair.of(loaded) }),
    })),
    Effect.catch(() => asPlexHasIt),
  );
}

/**
 * Load full metadata for library items (every audio/subtitle stream, intro/credits markers)
 * and plan playback from it. Channels are planned as they are.
 */
export function prepare(
  client: WebClient,
  server: VerifiedServer,
  item: MediaItem,
  options: {
    /** Picked in the player for the episode this one follows by itself. */
    readonly quality?: Quality | undefined;
    /** Where a room is, which counts there instead of the viewer's own place. */
    readonly atSeconds?: () => number;
  } = {},
) {
  const full = Library.tracksProgress(item)
    ? client.details(server, item.ratingKey)
    : Effect.succeed(item);
  // While the server plans, rather than after.
  return Effect.sync(() => preloadEngine(item.type)).pipe(
    Effect.andThen(full),
    Effect.flatMap((answer) => {
      // The place that the server is still to hear of is where the viewer was.
      const loaded = UnsentPlaces.onto(server, answer);
      const atSeconds = options.atSeconds?.() ?? Library.resumeMs(loaded) / 1000;
      if (loaded.type === "movie" || loaded.type === "episode")
        return planPreferred(client, server, loaded, options.quality, atSeconds);
      const prefs = initialPrefs(loaded);
      return planFor(client, server, loaded, prefs, atSeconds).pipe(
        Effect.map((intent): Planned => ({ item: loaded, intent, prefs })),
      );
    }),
  );
}

/** Plans a channel just tuned. One that cannot be played gives its tuner back. */
export function prepareLive(
  client: WebClient,
  server: VerifiedServer,
  channel: Channel,
  stream: LiveStream,
) {
  const { item, tuned } = stream;
  const prefs = initialPrefs(item);
  return Effect.sync(() => preloadEngine(item.type)).pipe(
    Effect.andThen(planFor(client, server, item, prefs, 0, tuned?.id)),
    Effect.map((intent): Planned => ({
      item,
      intent,
      prefs,
      live: { channel, ...(tuned === undefined ? {} : { tuned }) },
    })),
    Effect.tapError(() =>
      Effect.sync(() => {
        if (tuned !== undefined) release(client, server, tuned);
      }),
    ),
  );
}

/** The player's title block: an episode under its show, then year, runtime and library. */
function heading(item: MediaItem) {
  const { title, subtitle } = Facts.titles(item);
  const code = Library.episodeCode(item);
  return {
    title,
    ...(subtitle ? { detail: { text: subtitle, ...(code === undefined ? {} : { code }) } } : {}),
    ...(item.contentRating ? { rating: item.contentRating } : {}),
    meta: [
      item.year === undefined ? undefined : String(item.year),
      item.duration === undefined ? undefined : Format.duration(item.duration),
      item.librarySectionTitle,
    ].filter((fact) => fact !== undefined),
  };
}

const skipLabels = {
  intro: "Skip Intro",
  credits: "Skip Credits",
  commercial: "Skip Commercial",
} as const;

function skips(item: MediaItem): readonly SkipPrompt[] {
  return Markers.of(item).map((m) => ({
    label: skipLabels[m.kind],
    startMs: m.startMs,
    endMs: m.endMs,
  }));
}

/** Puts `url` on the clipboard; insecure origins and refused permissions report `Failed`. */
function copyText(url: string): Promise<CopyOutcome> {
  if (!window.isSecureContext || navigator.clipboard === undefined)
    return Promise.resolve("Failed");
  return navigator.clipboard.writeText(url).then(
    (): CopyOutcome => "Copied",
    (): CopyOutcome => "Failed",
  );
}

/**
 * Reports playback to the server: `/:/timeline` on a cadence and on state changes, and `stopped`
 * when the viewer leaves. The server counts the view from these. A failure shows until a later report
 * lands or the viewer dismisses it; playback is never interrupted by it.
 */
export function useProgress(
  client: WebClient,
  server: VerifiedServer,
  item: MediaItem,
  notices: Notices,
) {
  const state = useRef<ProgressState>(Progress.initial);
  /** The reports already on their way: the server makes sense of them only in order. */
  const sending = useRef<Promise<void>>(Promise.resolve());
  const latest = useRef({ client, server, item, notices });
  latest.current = { client, server, item, notices };
  /** The last place that the server took from here, by the title it was in. */
  const reported = useRef<{ readonly ratingKey: string; readonly timeMs: number }>(undefined);
  const ended = useRef(() => {});
  /** Whose player it is, also once another profile is there. */
  const viewer = useRef<string>(undefined);
  /** While it plays, the server hears of it from here and nowhere else. */
  const begin = useCallback(() => {
    ended.current();
    ended.current = UnsentPlaces.playing();
    viewer.current = UnsentPlaces.viewer();
  }, []);
  useEffect(() => {
    begin();
    return () => ended.current();
  }, [begin]);
  const keep = useCallback((of: typeof latest.current, report: ProgressReport, nowMs: number) => {
    const { current: last } = reported;
    const at = {
      timeMs: report.timeMs,
      durationMs: report.durationMs,
      watchedAtMs: nowMs,
      reportedMs: last?.ratingKey === of.item.ratingKey ? last.timeMs : undefined,
    };
    UnsentPlaces.keep(of.server, of.item, at, viewer.current);
  }, []);

  const dispatch = useCallback(
    (event: ProgressEvent) => {
      const current = latest.current;
      if (!Library.tracksProgress(current.item)) return Promise.resolve();
      const { next, reports } = Progress.step(state.current, event);
      state.current = next;
      for (const report of reports) {
        const isLast = report.state === "stopped";
        if (isLast) keep(current, report, event.nowMs);
        sending.current = sending.current.then(async () => {
          const result = await runResult(
            current.client.timeline(current.server, {
              ratingKey: current.item.ratingKey,
              key: current.item.key,
              ...report,
            }),
          );
          if (Result.isSuccess(result)) {
            const { ratingKey } = current.item;
            reported.current = { ratingKey, timeMs: report.timeMs };
            UnsentPlaces.arrived(current.server, ratingKey, event.nowMs, viewer.current);
            current.notices.settle("Progress");
          } else {
            if (!isLast) keep(current, report, event.nowMs);
            current.notices.remind("Progress", {
              text: "Your place is not being saved right now. Playback continues, and Multiplex keeps trying.",
              details: result.failure.detail ?? result.failure.message,
            });
          }
        });
      }
      if (event.kind === "Stopped" && reports.length > 0) Farewells.add(sending.current);
      if (event.kind === "Stopped") ended.current();
      return sending.current;
    },
    [keep],
  );

  const onSample = useCallback(
    (sample: PlaybackSample) => {
      const durationMs =
        latest.current.item.duration ??
        (Number.isFinite(sample.durationMs) ? sample.durationMs : 0);
      void dispatch({
        kind: sample.kind,
        state: sample.paused ? "paused" : "playing",
        timeMs: Progress.position({ ended: sample.ended, timeMs: sample.positionMs, durationMs }),
        durationMs,
        nowMs: Date.now(),
      });
    },
    [dispatch],
  );

  const stop = useCallback(() => dispatch({ kind: "Stopped", nowMs: Date.now() }), [dispatch]);
  /**
   * The title goes on in another player here, which reports from now on. Saying that it stopped would
   * have PMS end the stream of that one as well: both are the same viewer's.
   */
  const handOver = useCallback(() => {
    state.current = { kind: "Stopped" };
  }, []);
  /** Reports afresh: the viewer closed the player of a room, and comes back to it. */
  const restart = useCallback(() => {
    state.current = Progress.initial;
    begin();
  }, [begin]);
  // Leaving by any route (close, next episode, sign out) ends the server session.
  useEffect(
    () => () => {
      void stop();
    },
    [stop],
  );
  // Closing the tab or navigating away never runs React cleanup: send `stopped` as the page goes.
  useEffect(
    () =>
      onPageExit(window, {
        flush: () => {
          const current = latest.current;
          if (!Library.tracksProgress(current.item)) return;
          const nowMs = Date.now();
          const { next, reports } = Progress.step(state.current, { kind: "Stopped", nowMs });
          state.current = next;
          for (const report of reports) {
            // The page is going away, and may never hear whether this arrives: the next one asks.
            keep(current, report, nowMs);
            void current.client.timelineOnExit(current.server, {
              ratingKey: current.item.ratingKey,
              key: current.item.key,
              ...report,
            });
          }
        },
        // Restored from the back/forward cache: playback goes on, so reporting starts afresh.
        resume: () => {
          state.current = Progress.initial;
        },
      }),
    [keep],
  );
  return { onSample, stop, handOver, restart };
}

type ClientPlan = Extract<SubtitlePlan, { readonly kind: "Client" }>;

/**
 * Stops the transcode behind the playing intent whenever playback moves off it: a re-plan
 * (quality, audio, subtitles) replaces it, closing the player or switching episodes unmounts it,
 * and `pagehide` ends it as the page goes. A page restored from the back/forward cache calls
 * `onRestore` to re-plan at the playhead, because its old session was stopped.
 */
export function useTranscodeSession(args: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly planned: Planned | null;
  readonly onRestore: () => void;
}) {
  const latest = useRef(args);
  latest.current = args;
  const [sessions] = useState(() =>
    TranscodeSessions.make((session, options) => {
      const { client, server } = latest.current;
      // Nothing a viewer could do or notice if it fails: the server ends an idle one by itself.
      void client.stopTranscode(server, session, options);
    }),
  );

  useEffect(
    () => TranscodeSessions.onPageExit(window, sessions, () => latest.current.onRestore()),
    [sessions],
  );

  const intent = args.planned?.intent;
  const session = intent?.kind === "Hls" ? intent.session : undefined;
  useEffect(() => {
    if (session === undefined) return;
    sessions.attach(session);
    return () => sessions.detach(session);
  }, [sessions, session]);
}

/**
 * Settings popover groups plus the client-rendered subtitle track, if one is showing. `restore`
 * re-plans what plays after the back/forward cache restored the page (its transcode was stopped).
 */
export type TrackSettings = {
  readonly groups: readonly SettingsGroup[];
  readonly textTrack: TextTrackSource | undefined;
  readonly restore: () => void;
  /** What becomes of a stream that breaks off; for the player. */
  readonly recovery: Recovering;
  /** Re-plans because the viewer asked for it, and plays on. Resolves to why not, if it cannot. */
  readonly retry: () => Promise<Problem | undefined>;
};
/** The player's part of a `StreamRecovery`. */
type Recovering = {
  readonly onStreamLost: (loss: StreamLoss) => boolean;
  readonly onStreamFlows: () => void;
  readonly onStreamRuns: () => void;
  /** Whether the picture is still on its way back after an outage. */
  readonly isStill: () => boolean;
  readonly onStands: (stands: boolean) => void;
  readonly interruption: Interruption | undefined;
};

/**
 * Why a switch runs: a track pick re-plans only when the streamed tracks change; a quality change
 * and a stopped stream (page restore, or dropped by the server) always re-plan what plays, putting
 * its pair back on the server first.
 */
type SwitchReason = "Track" | "Quality" | "PageRestore" | "StreamLost" | "Retry";

/** What a failed switch leaves playing, and how to try again. */
function switchFailed(
  reason: SwitchReason,
  outcome: { readonly error: Described; readonly restoreError?: Described },
  hasQualityPicker: boolean,
): Problem {
  const retry = hasQualityPicker ? "Pick a quality to start it again." : "Reload this page.";
  switch (reason) {
    case "PageRestore":
      return Problem.of(outcome.error, {
        before: "Playback stopped while this page was in the background.",
        after: retry,
      });
    case "StreamLost":
      return Problem.of(outcome.error, {
        before: "The server stopped playback, and it did not start again.",
      });
    case "Retry":
      return Problem.of(outcome.error, { before: "Playback did not start again." });
    case "Quality":
      return Problem.of(outcome.error, {
        before: "The quality did not change, and playback continues as before.",
      });
    case "Track": {
      const failed = Problem.of(outcome.error, {
        before: "The audio and subtitles did not change, and playback continues as before.",
      });
      const { restoreError } = outcome;
      return restoreError === undefined
        ? failed
        : {
            ...failed,
            details: [failed.details, restoreError.detail ?? restoreError.message]
              .filter((detail) => detail !== undefined)
              .join("\n"),
          };
    }
  }
}

/**
 * Audio, subtitle and quality pickers for the settings popover. External SRT/ASS/VTT subtitles
 * are fetched, converted to WebVTT and shown as a native track with no transcode; embedded
 * subtitles re-plan onto a transcode that burns them in. Audio and quality choices re-plan
 * playback at the current position.
 *
 * A pick shows as selected only once the server streams it: a failed `selectStreams` or re-plan
 * leaves the playing tracks selected (so the same pick retries), and a newer pick makes any
 * older one still in flight stale.
 */
export function useTrackSettings(args: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly planned: Planned | null;
  readonly handle: RefObject<TransportHandle | null>;
  readonly onReplanned: (planned: Planned, resume: Resume) => void;
  readonly notices: Notices;
  /** Whether its server is there. */
  readonly reach: Reachability;
  /** Where a stream started again goes on, when that is where a room is. */
  readonly retryAt?: () => number;
  /** The picture runs again after the server was away. */
  readonly onReturn?: () => void;
}): TrackSettings {
  const { client, server, planned, handle } = args;
  /** Picks the server is known to stream; unset means the part's own selection. */
  const [chosen, setChosen] = useState<{ readonly audio?: string; readonly subtitle?: string }>({});
  const [clientTrack, setClientTrack] = useState<TextTrackSource | null>(null);
  /** Only the newest subtitle request may land; a later pick supersedes one still loading. */
  const request = useRef(0);
  /** Orders server-side switches the same way; see `TrackSwitch`. */
  const [switcher] = useState(TrackSwitch.make);
  const reopen = useRef<() => Promise<Problem | undefined>>(() => Promise.resolve(undefined));
  const { recovery, interruption } = useStreamRecovery({
    reach: args.reach,
    server: server.name,
    isInRoom: args.retryAt !== undefined,
    reopen: () => reopen.current(),
    leftSeconds: () => handle.current?.leftSeconds() ?? 0,
    onReturn: args.onReturn,
  });
  const recovering: Recovering = {
    onStreamLost: recovery.lost,
    onStreamFlows: recovery.flows,
    onStreamRuns: recovery.runs,
    isStill: recovery.isStill,
    onStands: recovery.stands,
    interruption,
  };
  const latest = useRef({ client, server, notices: args.notices });
  latest.current = { client, server, notices: args.notices };

  const showClient = useCallback(async (plan: ClientPlan, label: string) => {
    const ticket = ++request.current;
    const { client: c, server: s, notices } = latest.current;
    const result = await runResult(c.subtitles(s, plan));
    if (ticket !== request.current) return;
    if (Result.isFailure(result)) {
      setClientTrack(null);
      return notices.say(
        "Stream",
        Problem.of(result.failure, { before: "The subtitles did not load." }),
      );
    }
    notices.settle("Stream");
    const language = plan.stream.languageCode;
    setClientTrack({
      url: URL.createObjectURL(new Blob([result.success], { type: "text/vtt" })),
      label,
      isStyled: Subtitles.isStyled(result.success),
      ...(language === undefined ? {} : { language }),
    });
  }, []);

  // A blob URL pins the converted file in memory until it is revoked.
  useEffect(
    () => () => {
      if (clientTrack) URL.revokeObjectURL(clientTrack.url);
    },
    [clientTrack],
  );

  // A part whose selected subtitle is an external text file shows it at once, untranscoded. A
  // re-plan replaces the item with the pair it saved (same `ratingKey`), which is no new load.
  const loadedKey = planned?.item.ratingKey;
  const latestItem = useRef(planned?.item);
  latestItem.current = planned?.item;
  useEffect(() => {
    const loadedItem = latestItem.current;
    if (loadedKey === undefined || !loadedItem) return;
    // Also covers a subtitle picked later: one still loading must not land after the player closed.
    const cancel = () => {
      request.current++;
    };
    const selected = Streams.selectedSubtitle(loadedItem);
    const plan = Subtitles.plan(selected);
    if (plan.kind !== "Client") return cancel;
    const label =
      Streams.choices(Streams.subtitles(loadedItem)).find((c) => c.stream.id === plan.stream.id)
        ?.label ?? Streams.label(plan.stream);
    void showClient(plan, label);
    return cancel;
  }, [loadedKey, showClient]);

  // Leaving the item or the player makes any switch still in flight stale, and the next item's
  // part starts from what it loaded with.
  const onServer = useRef(planned?.onServer);
  onServer.current = planned?.onServer;
  useEffect(() => {
    if (onServer.current !== undefined) switcher.holds(onServer.current);
    return () => switcher.reset();
  }, [switcher, loadedKey]);

  if (!planned)
    return {
      groups: [],
      textTrack: undefined,
      restore: () => {},
      recovery: recovering,
      retry: () => Promise.resolve(undefined),
    };
  const { item, intent, prefs } = planned;
  const textTrack = clientTrack ?? undefined;
  const audio = Streams.choices(Streams.audio(item));
  const subtitles = Streams.choices(Streams.subtitles(item));
  const partId = Streams.partId(item);
  const audioSelected = chosen.audio ?? String(Streams.currentAudio(item)?.id ?? "");
  const subtitleSelected = chosen.subtitle ?? String(Streams.selectedSubtitle(item)?.id ?? "off");
  const subtitleStream = (id: string) =>
    id === "off" ? undefined : subtitles.find((c) => String(c.stream.id) === id);
  const keepTracks = () => {
    if (partId !== undefined) Storage.rememberChosenTracks(server.machineIdentifier, partId);
  };
  const playing: TrackSelection = {
    delivery: prefs.tracks,
    audioId: audioSelected,
    subtitleId: subtitleSelected,
  };

  /** A transcode a newer pick made stale was never attached: stop it now. */
  const discard = (stale: PlaybackIntent) => {
    if (stale.kind !== "Hls" || stale.session === undefined) return;
    // As in `useTranscodeSession`: the server ends an idle one by itself.
    void client.stopTranscode(server, stale.session);
  };

  // Music and live streams offer no quality picker (nor any other settings).
  const hasQualityPicker = !(intent.media !== "video" || (intent.kind === "Hls" && intent.live));

  /**
   * Move playback to `to` (planned with `next`). `commit` records the pick only once the server
   * streams it and no newer pick has started; a failure keeps the playing tracks selected.
   *
   * Every switch saves the complete audio and subtitle pair of `to` through the switcher's queue
   * whenever the server holds another pair: a quality change or page restore (`to` is what plays)
   * thereby puts back what plays before it plans, and no re-plan starts while an earlier write is
   * in flight.
   */
  function attempt(
    to: TrackSelection,
    next: Prefs,
    reason: SwitchReason,
    commit: () => void,
  ): Promise<Problem | undefined> {
    const replan: Replan = reason === "Track" ? "IfChanged" : "Always";
    const goesOnAt = (): Resume => {
      const here = resumeFrom(handle);
      if (reason !== "Retry" && reason !== "StreamLost") return here;
      const atSeconds = args.retryAt?.() ?? here.atSeconds;
      return { atSeconds, autoplay: reason === "Retry" || here.autoplay };
    };
    // The server holds `to` once the switcher saved it, and planning reads the part's flags.
    const nextItem = Streams.withSelection(item, {
      audioId: to.audioId,
      subtitleId: to.subtitleId,
    });
    // `selectStreams` and planning fail differently; both carry a reader-facing message.
    return switcher
      .run<PlaybackIntent, Described>({
        from: playing,
        to,
        replan,
        ...(partId === undefined
          ? {}
          : {
              persist: (streams) => runResult(client.selectStreams(server, partId, streams)),
            }),
        plan: () => runResult(planFor(client, server, nextItem, next, goesOnAt().atSeconds)),
        discard,
      })
      .then((outcome) => {
        switch (outcome.kind) {
          case "Superseded":
            return undefined;
          case "Failed":
            return switchFailed(reason, outcome, hasQualityPicker);
          case "Replanned":
            // The player kept going (or stayed paused) while the new stream was planned: resume
            // from where it is now, in the same play state.
            args.onReplanned({ item: nextItem, intent: outcome.planned, prefs: next }, goesOnAt());
            args.notices.settle("Stream");
            commit();
            return undefined;
          case "Kept":
            args.notices.settle("Stream");
            commit();
            return undefined;
        }
      });
  }
  /** Resolves once the server has answered. */
  const switchTo = (...how: Parameters<typeof attempt>) =>
    attempt(...how).then((problem) => {
      if (problem !== undefined) args.notices.say("Stream", problem);
    });

  // The restored page re-plans through the switcher like a quality change, so the server holds
  // what plays (a dropped write may have left another pair) before the new transcode starts.
  const restore = () => void switchTo(playing, prefs, "PageRestore", () => {});
  reopen.current = () => attempt(playing, prefs, "StreamLost", () => {});
  const retry = () =>
    recovery.state().kind === "Flowing"
      ? attempt(playing, prefs, "Retry", () => {})
      : recovery.again().then(() => undefined);
  if (!hasQualityPicker) return { groups: [], textTrack, restore, recovery: recovering, retry };

  const groups: SettingsGroup[] = [];
  if (partId !== undefined && audio.length > 0)
    groups.push({
      id: "audio",
      label: "Audio Stream",
      choices: audio.map((c) => ({ id: String(c.stream.id), label: c.label })),
      selected: audioSelected,
      onSelect: (id) => {
        const subtitle = Subtitles.plan(subtitleStream(subtitleSelected)?.stream);
        const tracks = Subtitles.delivery(subtitle, true);
        return switchTo(
          { ...playing, delivery: tracks, audioId: id },
          { ...prefs, tracks },
          "Track",
          () => {
            keepTracks();
            setChosen((c) => ({ ...c, audio: id }));
          },
        );
      },
    });
  if (partId !== undefined && subtitles.length > 0)
    groups.push({
      id: "subtitles",
      label: "Subtitles",
      choices: [
        { id: "off", label: "None" },
        ...subtitles.map((c) => ({ id: String(c.stream.id), label: c.label })),
      ],
      selected: subtitleSelected,
      note:
        planned?.intent.kind === "Hls" && planned.intent.encodedForSubtitle
          ? Subtitles.loss(
              Streams.video(item),
              audio.find((c) => String(c.stream.id) === audioSelected)?.stream,
            )
          : undefined,
      onSelect: (id) => {
        const choice = subtitleStream(id);
        const plan = Subtitles.plan(choice?.stream);
        const tracks = Subtitles.delivery(plan, chosen.audio !== undefined);
        // Client-rendered and Off keep the current stream when no transcode is involved; a new
        // burned-in subtitle always re-plans onto a fresh session.
        return switchTo(
          { ...playing, delivery: tracks, subtitleId: id },
          { ...prefs, tracks },
          "Track",
          () => {
            keepTracks();
            setChosen((c) => ({ ...c, subtitle: id }));
            if (plan.kind === "Client" && choice) void showClient(plan, choice.label);
            else {
              request.current++;
              setClientTrack(null);
            }
          },
        );
      },
    });
  groups.push({
    id: "quality",
    label: "Quality",
    choices: Quality.presets.map((q) => ({
      id: Quality.id(q),
      label: q.kind === "Original" ? Facts.originalQuality(item) : Quality.label(q),
    })),
    selected: Quality.id(prefs.quality),
    onSelect: (id) => {
      const quality = Quality.presets.find((q) => Quality.id(q) === id);
      if (quality)
        return switchTo(playing, { ...prefs, quality, qualityPicked: true }, "Quality", () => {});
    },
  });
  return { groups, textTrack, restore, recovery: recovering, retry };
}

const noticeCard =
  "bg-popover text-popover-foreground flex items-center justify-between gap-3 rounded-xl border px-4 py-3 text-sm shadow-lg";

function PlayerNotice(props: { readonly notices: Notices; readonly flow: Flow }) {
  const { notices } = props;
  const { problem, topic } = notices;
  // It says that playback continues, so it goes once the picture stands still.
  const isUntrue = topic === "Progress" && props.flow !== "Playing";
  return problem === null || isUntrue ? null : (
    <div className={cn(noticeCard, "items-start")} role="alert">
      <div className="min-w-0 py-1">
        <p className="text-pretty">{problem.text}</p>
        <ProblemDetails problem={problem} />
      </div>
      <Button type="button" variant="ghost" size="sm" onClick={notices.dismiss}>
        Dismiss
      </Button>
    </div>
  );
}

/** Lays a notice over the picture, under the title, so it never takes room from the video. */
const OverPicture = (props: { readonly children: ReactNode }) => (
  <div className="absolute inset-x-[max(1.5rem,var(--edge-x))] top-36 z-30 flex max-w-md flex-col gap-3">
    {props.children}
  </div>
);

export function SoloPlayer(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  /** Its stream can still be on the way: the player is there before it. */
  readonly playing: PlayerStage;
  readonly onClose: () => void;
  readonly session: Session;
  /** Whether the server is there. */
  readonly reach: Reachability;
  /** Makes a room of what plays, for these friends. Resolves to why it did not. */
  readonly onStartRoom: (here: Here) => Promise<Problem | undefined>;
  /** Puts `item` in place of this one. `quality` is what the viewer picked here, if they did. */
  readonly onPlayNext: (item: MediaItem, quality: Quality | undefined) => void;
  /** After the final `stopped` report lands, so Continue Watching reflects this session. */
  readonly onProgressSaved: () => void;
}) {
  const { client, server } = props;
  const { stream, channel: wanted } = props.playing;
  const opened = stream.kind === "Open" ? stream.planned : null;
  /** The stream that took the place of the first: another quality, other tracks, or started again. */
  const [replaced, setReplaced] = useState<{
    readonly planned: Planned;
    readonly resume: Resume;
  }>();
  const planned = replaced?.planned ?? opened;
  const item = planned?.item ?? props.playing.item;
  const intent = planned?.intent;
  // Opening an item plays it from its resume point.
  const start: Resume = replaced?.resume ?? {
    atSeconds: Library.resumeMs(item) / 1000,
    autoplay: true,
  };
  const notices = useNotice();
  const autoPlay = useAutoPlay();
  const handle = useRef<TransportHandle>(null);
  const [flow, setFlow] = useState<Flow>("Playing");
  const { say } = notices;
  // A re-plan swaps in the item with its new stream pair; the episode itself never changes here.
  const episode = opened?.item.type === "episode" ? opened.item : undefined;
  const next = useNextEpisode(client, server, episode, say);
  const progress = useProgress(client, server, item, notices);
  const onReplanned = (replanned: Planned, resume: Resume) =>
    setReplaced({ planned: replanned, resume });
  const settings = useTrackSettings({
    client,
    server,
    planned,
    handle,
    onReplanned,
    notices,
    reach: props.reach,
  });
  useTranscodeSession({
    client,
    server,
    planned,
    onRestore: settings.restore,
  });

  async function retune(channel: LiveChannel) {
    const outcome = await retuned(client, server, channel, (tuned) =>
      prepareLive(client, server, channel.channel, tuned),
    );
    if (Result.isFailure(outcome)) return outcome.failure;
    notices.settle("Stream");
    onReplanned(outcome.success, { atSeconds: 0, autoplay: true });
    return undefined;
  }
  // While it is tuned, the guide already says what is on.
  const tuning = useMemo(() => (wanted === undefined ? undefined : { channel: wanted }), [wanted]);
  const channel = planned?.live ?? tuning;
  const live = useLiveChannel({
    client,
    server,
    live: channel,
    onRetune: retune,
    onError: (problem) => say("Stream", problem),
  });

  const finish = () => void progress.stop().then(props.onProgressSaved);

  function playNext(following: MediaItem) {
    finish();
    props.onPlayNext(following, planned?.prefs.qualityPicked ? planned.prefs.quality : undefined);
  }

  function retry() {
    // It says why by itself when it fails again.
    if (stream.kind === "Failed") return stream.retry().then(() => undefined);
    return channel === undefined ? settings.retry() : retune(channel);
  }

  const upNext = next ? upNextPrompt(next, item, autoPlay.on, () => playNext(next)) : undefined;

  /** Goes on with the same quality and tracks: the server has them selected for what plays. */
  const startRoom = async (from: Planned, users: readonly number[]) =>
    props.onStartRoom({
      item: from.item,
      users,
      place: () => {
        const { atSeconds, autoplay } = resumeFrom(handle);
        // Until its stream opens, the player has no place but the one it is to start at.
        return { atSeconds: atSeconds || start.atSeconds, autoplay };
      },
      plan: (atSeconds) =>
        planFor(client, server, from.item, from.prefs, atSeconds).pipe(
          Effect.map((again): Planned => ({ ...from, intent: again })),
        ),
      handOver: progress.handOver,
    });

  return (
    <Transport
      {...(planned && planned.live === undefined && canWatchTogether(planned.item)
        ? {
            startRoom: (close: () => void) => (
              <StartRoomPanel>
                <InviteHere
                  client={client}
                  session={props.session}
                  onStart={async (users) => {
                    const problem = await startRoom(planned, users);
                    if (problem === undefined) return;
                    close();
                    say("Room", problem);
                  }}
                  onCancel={close}
                />
              </StartRoomPanel>
            ),
          }
        : {})}
      intent={intent}
      {...(stream.kind === "Failed" ? { problem: stream.problem } : {})}
      {...(live?.view ?? heading(item))}
      startAtSeconds={start.atSeconds}
      {...(item.duration ? { lengthSeconds: item.duration / 1000 } : {})}
      autoplay={start.autoplay}
      drift={{ kind: "Solo" }}
      handle={handle}
      settings={settings.groups}
      remembersSpeed
      toggles={
        channel !== undefined || (intent?.kind === "Hls" && intent.live) ? [] : [autoPlay.toggle]
      }
      {...(settings.textTrack ? { textTrack: settings.textTrack } : {})}
      skips={skips(item)}
      {...(upNext ? { upNext } : {})}
      onSample={live?.onSample ?? progress.onSample}
      onStreamLost={live?.onStreamLost ?? settings.recovery.onStreamLost}
      onStreamFlows={settings.recovery.onStreamFlows}
      onStreamRuns={settings.recovery.onStreamRuns}
      {...(settings.recovery.interruption ? { interruption: settings.recovery.interruption } : {})}
      {...(stream.kind === "Opening" ? {} : { onRetry: retry })}
      onFlow={(now) => {
        setFlow(now);
        settings.recovery.onStands(now !== "Playing");
      }}
      onSeek={() => {}}
      onPlayPause={() => {}}
      onClose={() => {
        finish();
        props.onClose();
      }}
    >
      <OverPicture>
        <PlayerNotice notices={notices} flow={flow} />
      </OverPicture>
    </Transport>
  );
}

/** A room says where to start, and when. */
const notYet: Resume = { atSeconds: 0, autoplay: false };

export function TogetherSession(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly session: Session;
  /** Whether the server is there. */
  readonly reach: Reachability;
  readonly room: RoomData;
  readonly sync: SyncPlaySession;
  readonly item: MediaItem;
  readonly probe: PositionProbe;
  /** Set when the others are on their way here too, from the episode before. */
  readonly follows?: Follows;
  /** Set when the title played here already: the room goes on with it, from there. */
  readonly goesOn?: GoesOn;
  /** Finds or makes the room of the next episode. */
  readonly onOpenNext: OpenNext;
  /** Give up the seat for good. The others keep the room. */
  readonly onLeave: () => void;
  readonly onProgressSaved: () => void;
}) {
  const { client, server, sync, probe, follows, goesOn } = props;
  const handle = useRef<TransportHandle>(null);
  const [planned, setPlanned] = useState<Planned | null>(goesOn?.planned ?? null);
  // The player loads paused behind the lobby; the room's commands decide when it plays.
  const [start, setStart] = useState<Resume>(goesOn?.resume ?? notYet);
  /** Whether the room still has to hear where it is: from the player here, as soon as that can play. */
  const isUntold = useRef(goesOn !== undefined);
  /**
   * Following, the viewer goes along once the room plays. Who closes the player stays in the lobby,
   * whatever the others do, until they press Join. That opens the player before its stream is there.
   */
  const [part, setPart] = useState<"Following" | "Closed" | "Joined">(() =>
    goesOn !== undefined
      ? "Joined"
      : follows === undefined && Route.roomStep(window.history.state) === "Lobby"
        ? "Closed"
        : "Following",
  );
  /** Picked in the player that was closed, or in that of the episode before. */
  const quality = useRef(follows?.quality);
  const notices = useNotice(follows ? leftOut(follows) : null);
  const [flow, setFlow] = useState<Flow>("Playing");
  const { say } = notices;
  const [picking, setPicking] = useState(false);
  /** Friends invited since the room was opened; the room itself lists the ones before. */
  const [invited, setInvited] = useState<
    readonly { readonly id: number; readonly title: string }[]
  >([]);
  const { users } = props.room;
  const members = useMemo(
    () => [...users, ...invited.filter((friend) => !users.some((user) => user.id === friend.id))],
    [users, invited],
  );
  const view = useRoom(sync, props.room, props.session, members);
  const live = view.phase === "live" || goesOn !== undefined;
  const isClosed = part === "Closed";
  // Everybody comes from the episode before: no lobby in between, and nobody has to press Start.
  const isArriving = follows !== undefined && part === "Following" && (live || view.connected);
  const isShown = !isClosed && (isArriving || (live && (planned !== null || part === "Joined")));
  const item = planned?.item ?? props.item;
  const progress = useProgress(client, server, item, notices);
  const onReplanned = (replanned: Planned, resume: Resume) => {
    setPlanned(replanned);
    setStart(resume);
  };
  /** Whether anybody in the room has a picture, as far as they say. */
  const standstill = useRef<Standstill>(Standstill.someone);
  useEffect(
    () =>
      sync.subscribe(() => {
        const ready = Array.from(sync.seats().values(), (seat) => seat.isReady);
        standstill.current = Standstill.next(standstill.current, ready, sync.state(), Date.now());
      }),
    [sync],
  );
  const settings = useTrackSettings({
    client,
    server,
    planned,
    handle,
    onReplanned,
    notices,
    reach: props.reach,
    // The room went on meanwhile, unless nobody in it had a picture.
    retryAt: () => {
      const now = Date.now();
      const back = Standstill.goesBackTo(standstill.current, now);
      return (back ?? Arbiter.positionAt(sync.state(), now)) / 1000;
    },
    onReturn: () => {
      const back = Standstill.goesBackTo(standstill.current, Date.now());
      if (back !== undefined) void act(sync.seek(back));
    },
  });
  useTranscodeSession({
    client,
    server,
    planned,
    onRestore: settings.restore,
  });

  const { isStill } = settings.recovery;
  useEffect(() => {
    // Until the picture runs again after an outage, the room has nothing to correct here.
    probe.current = () => (isStill() ? undefined : handle.current?.measuredPositionMs());
    return () => {
      probe.current = () => undefined;
    };
  }, [probe, isStill]);

  // Plan right away: the player buffers behind the lobby, and its buffer is what `Set.ready` says.
  useEffect(() => {
    // In a lobby that the viewer went back to, the server is not asked for anything.
    if (planned || isClosed) return;
    let cancelled = false;
    const atSeconds = () => Arbiter.positionAt(sync.state(), Date.now()) / 1000;
    const options = { atSeconds, quality: quality.current };
    runResult(prepare(client, server, props.item, options)).then((result) => {
      if (cancelled) return;
      if (Result.isSuccess(result)) return setPlanned(result.success);
      if (part === "Joined" || follows !== undefined) toLobby.current();
      say("Play", Problem.of(result.failure, { before: `${props.item.title} could not start.` }));
    });
    return () => {
      cancelled = true;
    };
  }, [planned, isClosed, part, follows, client, server, sync, props.item, say]);

  const ready = useReadyPublisher(sync, view.connected, notices);
  const rejoin = useReconnect(sync, notices);

  const act = (effect: ReturnType<SyncPlaySession["seek"]>) =>
    runResult(effect).then((result) => {
      if (Result.isFailure(result)) say("Room", Problem.of(result.failure));
      else notices.settle("Room");
    });

  /** Tells the room to play or pause, and where. */
  function tell(paused: boolean, positionMs: number) {
    isUntold.current = false;
    return act(sync.setPaused(paused, positionMs));
  }

  const savePlace = () => void progress.stop().then(props.onProgressSaved);
  function leave() {
    savePlace();
    props.onLeave();
  }

  /** Closes the player. The seat stays, and says that nothing plays here. */
  function close() {
    goingOn.cancel();
    if (isUntold.current) void tell(!start.autoplay, start.atSeconds * 1000);
    savePlace();
    if (planned?.prefs.qualityPicked) quality.current = planned.prefs.quality;
    setPart("Closed");
    setPlanned(null);
    setStart(notYet);
    ready.report(false);
    closed();
  }
  function join() {
    progress.restart();
    notices.settle("Play");
    view.follow();
    setPart("Joined");
  }
  const closed = useRoomSteps({
    roomId: props.room.id,
    isShown,
    onBack: close,
    onForward: join,
  });
  const toLobby = useRef(close);
  toLobby.current = close;

  useEffect(() => {
    if (follows === undefined) return;
    const abort = new AbortController();
    void runCancellable(NextRoom.start(sync, props.room, follows.awaited), abort.signal).then(
      (result) => {
        if (result !== undefined && Result.isFailure(result))
          say("Room", Problem.of(result.failure));
      },
    );
    return () => abort.abort();
  }, [follows, sync, props.room, say]);

  const autoPlay = useAutoPlay();
  const episode = item.type === "episode" ? props.item : undefined;
  const next = useNextEpisode(client, server, episode, say);
  const goingOn = useGoingOn({
    client,
    session: props.session,
    server,
    room: props.room,
    sync,
    next,
    durationMs: item.duration,
    autoPlay: autoPlay.on,
    isShown,
    seated: view.seats.length,
    notices,
    open: props.onOpenNext,
    enter: (go) => {
      savePlace();
      go(planned?.prefs.qualityPicked ? planned.prefs.quality : quality.current);
    },
  });
  const upNext = next
    ? {
        ...upNextPrompt(next, item, autoPlay.on, (why) => void goingOn.goOn(why)),
        ...goingOn.card,
      }
    : undefined;

  const disconnected = view.connected ? null : (
    <div className={noticeCard} role="status">
      <span>
        {isShown && flow === "Playing"
          ? "Disconnected from the room. Playback continues here; reconnect to join it again."
          : "Disconnected from the room. Reconnect to join it again."}
      </span>
      <Button
        type="button"
        variant="outline"
        size="sm"
        loading={rejoin.reconnecting}
        onClick={() => void rejoin.reconnect()}
      >
        Reconnect
      </Button>
    </div>
  );
  const banner = (
    <>
      <PlayerNotice notices={notices} flow={flow} />
      {disconnected}
      {goingOn.haveGoneOn && next ? (
        <div className={noticeCard} role="status">
          <span>
            {view.seats.some((seat) => !seat.you) ? "Others" : "The others"} have gone on to{" "}
            {Library.episodeCode(next) ?? next.title}.
          </span>
          <Button
            type="button"
            variant="outline"
            size="sm"
            loading={goingOn.isOpening}
            onClick={() => void goingOn.goOn("Asked")}
          >
            Follow
          </Button>
        </div>
      ) : null}
    </>
  );

  const roomUrl = Route.href({ kind: "Room", roomId: props.room.id }, window.location.origin);
  const link = { url: roomUrl, copy: () => copyText(roomUrl) };
  const inviteFriends = (onDone: () => void) => (
    <InviteFriends
      client={client}
      session={props.session}
      roomId={props.room.id}
      members={new Set(members.map((member) => member.id))}
      onInvited={(friends) => setInvited((now) => [...now, ...friends])}
      onDone={onDone}
    />
  );
  const { title, detail, rating, meta } = heading(item);
  const poster = useServerImage(itemPosterThumb(item), 320, 480);
  const backdrop = useServerImage(item.art ?? item.grandparentArt, 1280, 720);
  const pictureOf = usePictures(true);
  const people = People.of(
    members.map((member) => {
      const you = member.id === props.session.user.id;
      return {
        name: you ? props.session.user.title : member.title,
        picture: pictureOf(member.id),
        you,
      };
    }),
    view.seats,
  );
  const here = People.here(people);
  const lobby = isShown ? null : (
    <div className="flex min-w-0 flex-1 flex-col gap-4 px-4 py-4 pb-24 md:px-8 md:pb-8">
      {banner}
      <Room
        title={title}
        {...(detail ? { subtitle: detail.text } : {})}
        badges={[Facts.typeLabel(item.type), ...meta.slice(0, 2), ...(rating ? [rating] : [])]}
        {...(poster ? { posterUrl: poster } : {})}
        {...(backdrop ? { backdropUrl: backdrop } : {})}
        people={people}
        isHost={view.isHost}
        hasStarted={live}
        canStart={view.connected && (planned !== null || isClosed)}
        onStart={() => {
          if (live || isClosed) join();
          if (!live) void act(sync.setPaused(false, 0));
        }}
        onLeave={leave}
        link={link}
        onInviteFriends={() => setPicking(true)}
      />
      {!planned && !isClosed ? (
        <div className="flex justify-center py-2">
          <Spinner label="Preparing playback" />
        </div>
      ) : null}
      <Dialog open={picking} onOpenChange={setPicking}>
        <DialogPopup className="max-w-md">
          <DialogHeader>
            <DialogTitle>Invite Friends</DialogTitle>
            <DialogDescription>Add more people to this Watch Together session.</DialogDescription>
          </DialogHeader>
          <DialogPanel>{inviteFriends(() => setPicking(false))}</DialogPanel>
        </DialogPopup>
      </Dialog>
    </div>
  );
  const [cameAtMs] = useState(() => (follows ? Date.now() : undefined));
  const news = useRoomNews(sync, props.session, members, isShown, () =>
    isGoingOn(sync.state(), upNext, item.duration, cameAtMs, Date.now()),
  );
  if (!planned && !isShown) return lobby;

  return (
    <>
      <Transport
        intent={planned?.intent}
        {...heading(item)}
        {...(item.duration ? { lengthSeconds: item.duration / 1000 } : {})}
        subtitle={
          !view.connected
            ? "Watching without the room"
            : live
              ? `Watching together · ${here.length} in room`
              : "Starts when the others are here"
        }
        startAtSeconds={start.atSeconds}
        autoplay={start.autoplay}
        {...(view.command ? { command: view.command } : {})}
        // Without the room there is nothing to be in sync with.
        drift={view.connected ? view.drift : { kind: "Solo" }}
        seats={view.connected ? here : []}
        roomPanel={
          <RoomPanel
            seats={view.connected ? here : []}
            link={link}
            onLeave={leave}
            {...(view.isHost ? { invite: inviteFriends } : {})}
          />
        }
        handle={handle}
        settings={settings.groups}
        {...(settings.textTrack ? { textTrack: settings.textTrack } : {})}
        skips={skips(item)}
        toggles={episode ? [autoPlay.toggle] : []}
        {...(upNext ? { upNext } : {})}
        onSample={progress.onSample}
        onStreamLost={settings.recovery.onStreamLost}
        onStreamFlows={settings.recovery.onStreamFlows}
        onStreamRuns={settings.recovery.onStreamRuns}
        {...(settings.recovery.interruption
          ? { interruption: settings.recovery.interruption }
          : {})}
        onRetry={settings.retry}
        onFlow={(now) => {
          setFlow(now);
          settings.recovery.onStands(now !== "Playing");
        }}
        onReadiness={(isReady) => {
          ready.report(isReady);
          const at = handle.current?.positionMs();
          if (isReady && isUntold.current && at !== undefined) void tell(!start.autoplay, at);
        }}
        onSeek={(ms) => void (isUntold.current ? tell(!start.autoplay, ms) : act(sync.seek(ms)))}
        onPlayPause={(paused, ms) => void tell(paused, ms)}
        onClose={close}
        hidden={!isShown}
      >
        {lobby ? null : <OverPicture>{banner}</OverPicture>}
        <RoomNewsLine news={news} />
      </Transport>
      {lobby}
    </>
  );
}

/** Says who could not come along, once the player of the next episode is there. */
const leftOut = ({ leftOut: names }: Follows) =>
  names.length === 0
    ? null
    : {
        topic: "Room" as const,
        problem: Problem.say(
          `${new Intl.ListFormat("en").format(names)} could not be invited to this episode, because Plex did not let you. Somebody who is friends with them on Plex has to start it for them.`,
        ),
      };

/**
 * Rejoins a room whose link dropped; the room's replayed state then moves the player. Leaving the
 * page abandons an attempt still under way, so it never takes a seat nobody is in.
 */
function useReconnect(sync: SyncPlaySession, notices: Notices) {
  const [reconnecting, setReconnecting] = useState(false);
  const leaving = useRef<AbortController | null>(null);
  useEffect(() => () => leaving.current?.abort(), [sync]);
  async function reconnect() {
    const abort = new AbortController();
    leaving.current = abort;
    setReconnecting(true);
    notices.settle("Room");
    const result = await runCancellable(sync.reconnect(), abort.signal);
    if (result === undefined) return;
    setReconnecting(false);
    if (Result.isFailure(result))
      notices.say(
        "Room",
        Problem.of(result.failure, { after: "Playback continues here without the room." }),
      );
  }
  return { reconnecting, reconnect };
}

/**
 * Publishes the player's buffer readiness as SyncPlay `Set.ready`, once per change. Each room
 * gets a fresh publisher, and a reconnect re-sends the current readiness to the new link.
 */
function useReadyPublisher(sync: SyncPlaySession, connected: boolean, notices: Notices) {
  const latest = useRef(notices);
  latest.current = notices;
  const publisher = useMemo(
    () =>
      ReadyPublisher.make({
        isOpen: () => sync.isOpen(),
        send: (ready) => runResult(sync.setReady(ready)),
        onError: (error) => latest.current.say("Room", Problem.of(error)),
      }),
    [sync],
  );
  useEffect(() => {
    if (connected) publisher.relink();
  }, [publisher, connected]);
  return publisher;
}
