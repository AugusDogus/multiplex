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
import { Progress, type ProgressEvent, type ProgressState } from "../client/progress";
import { Markers, resolveUpNext, Streams } from "../client/streams";
import { type SubtitlePlan, Subtitles } from "../client/subtitles";
import { ReadyPublisher } from "../client/syncplay/readiness";
import type { SyncPlaySession } from "../client/syncplay/session";
import type { Room as RoomData } from "../client/together";
import { Button } from "../components/ui/button";
import {
  Dialog,
  DialogDescription,
  DialogHeader,
  DialogPanel,
  DialogPopup,
  DialogTitle,
} from "../components/ui/dialog";
import { itemPosterThumb } from "./Home";
import {
  type CopyOutcome,
  People,
  type PlaybackSample,
  Room,
  RoomPanel,
  type SettingsGroup,
  type SkipPrompt,
  type TextTrackSource,
  Transport,
  type TransportHandle,
  UpNext,
  type UpNextPrompt,
} from "../components/ui";
import { type LiveChannel, release, retuned, useLiveChannel } from "./liveChannel";
import { Spinner } from "./Loading";
import { onPageExit } from "./pageExit";
import { InviteFriends } from "./People";
import { Route } from "./router";
import { preloadEngine } from "./preloadEngine";
import { describe, runCancellable, runResult } from "./run";
import { useServerImage } from "./serverImages";
import { Storage } from "./storage";
import { StreamRecovery } from "./streamRecovery";
import type { TrackSelection } from "./trackSelection";
import { type Replan, TrackSwitch } from "./trackSwitch";
import { TranscodeSessions } from "./transcodeSessions";
import { useRoom } from "./useRoom";

/** The viewer's quality ceiling and track delivery; changing either re-plans playback. */
type Prefs = { readonly quality: Quality; readonly tracks: TrackDelivery };

export type Planned = {
  readonly item: MediaItem;
  readonly intent: PlaybackIntent;
  /** What the intent was planned with, so a later choice changes only what it must. */
  readonly prefs: Prefs;
  /** Set when a channel plays rather than something from a library. */
  readonly live?: LiveChannel;
};

/** Mutable hook the SyncPlay session reads to measure real player drift. */
export type PositionProbe = { current: () => number | undefined };

/** Where a replacement stream starts, and whether it plays or stays paused as the old one was. */
type Resume = { readonly atSeconds: number; readonly autoplay: boolean };

/** Captured as a re-plan swaps streams, so a paused viewer stays paused at the same spot. */
const resumeFrom = (handle: RefObject<TransportHandle | null>): Resume => ({
  atSeconds: (handle.current?.positionMs() ?? 0) / 1000,
  autoplay: handle.current?.playing() ?? true,
});

/**
 * Start how Plex says: a selected embedded subtitle is burned in over HLS. External SRT/ASS/VTT
 * subtitles need nothing here (rendered client-side).
 */
const initialPrefs = (item: MediaItem): Prefs => ({
  quality: Quality.original,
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
  tunedId?: string,
) {
  // Timelines start at zero; Transport seeks to the resume point so room positions stay absolute.
  return client.plan(server, item, browserMediaEnvironment(), {
    offsetSeconds: 0,
    viewport: viewport(),
    quality: prefs.quality,
    tracks: prefs.tracks,
    ...(tunedId === undefined ? {} : { tunedId }),
  });
}

/**
 * Load full metadata for library items (every audio/subtitle stream, intro/credits markers)
 * and plan playback from it. Channels and photos are planned as they are.
 */
export function prepare(client: WebClient, server: VerifiedServer, item: MediaItem) {
  const full = Library.tracksProgress(item)
    ? client.details(server, item.ratingKey)
    : Effect.succeed(item);
  // While the server plans, rather than after.
  return Effect.sync(() => preloadEngine(item.type)).pipe(
    Effect.andThen(full),
    Effect.flatMap((loaded) => {
      const prefs = initialPrefs(loaded);
      return planFor(client, server, loaded, prefs).pipe(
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
    Effect.andThen(planFor(client, server, item, prefs, tuned?.id)),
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

function artwork(server: VerifiedServer, item: MediaItem) {
  return item.thumb ? Library.imageUrl(server, item.thumb, 600, 600) : undefined;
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

function skips(item: MediaItem): readonly SkipPrompt[] {
  return Markers.of(item).map((m) => ({
    label: m.kind === "intro" ? "Skip Intro" : "Skip Credits",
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
 * Reports playback to the server: `/:/timeline` on a cadence and on state changes, one scrobble
 * past 90%, and `stopped` when the viewer leaves. Failures surface through `onError` once each;
 * playback is never interrupted by them.
 */
function useProgress(
  client: WebClient,
  server: VerifiedServer,
  item: MediaItem,
  onError: (message: string) => void,
) {
  const state = useRef<ProgressState>(Progress.initial);
  const latest = useRef({ client, server, item, onError });
  latest.current = { client, server, item, onError };

  const dispatch = useCallback((event: ProgressEvent) => {
    const current = latest.current;
    if (!Library.tracksProgress(current.item)) return Promise.resolve();
    const { next, actions } = Progress.step(state.current, event);
    state.current = next;
    return Promise.all(
      actions.map((action) =>
        runResult(
          action.kind === "Timeline"
            ? current.client.timeline(current.server, {
                ratingKey: current.item.ratingKey,
                key: current.item.key,
                state: action.state,
                timeMs: action.timeMs,
                durationMs: action.durationMs,
              })
            : current.client.scrobble(current.server, current.item.ratingKey),
        ).then((result) => {
          if (Result.isFailure(result))
            current.onError(
              `Watch progress was not saved to ${current.server.name}: ${describe(result.failure)} Playback continues.`,
            );
        }),
      ),
    ).then(() => undefined);
  }, []);

  const onSample = useCallback(
    (sample: PlaybackSample) => {
      const durationMs =
        latest.current.item.duration ??
        (Number.isFinite(sample.durationMs) ? sample.durationMs : 0);
      void dispatch({
        kind: sample.kind,
        state: sample.paused ? "paused" : "playing",
        timeMs: sample.positionMs,
        durationMs,
        nowMs: Date.now(),
      });
    },
    [dispatch],
  );

  const stop = useCallback(() => dispatch({ kind: "Stopped", nowMs: Date.now() }), [dispatch]);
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
          const { next, actions } = Progress.step(state.current, {
            kind: "Stopped",
            nowMs: Date.now(),
          });
          state.current = next;
          for (const action of actions)
            if (action.kind === "Timeline")
              // The page is going away; there is no one left to show the outcome to.
              void current.client.timelineOnExit(current.server, {
                ratingKey: current.item.ratingKey,
                key: current.item.key,
                state: action.state,
                timeMs: action.timeMs,
                durationMs: action.durationMs,
              });
        },
        // Restored from the back/forward cache: playback goes on, so reporting starts afresh.
        resume: () => {
          state.current = Progress.initial;
        },
      }),
    [],
  );
  return { onSample, stop };
}

type ClientPlan = Extract<SubtitlePlan, { readonly kind: "Client" }>;

/**
 * Stops the transcode behind the playing intent whenever playback moves off it: a re-plan
 * (quality, audio, subtitles) replaces it, closing the player or switching episodes unmounts it,
 * and `pagehide` ends it as the page goes. A page restored from the back/forward cache calls
 * `onRestore` to re-plan at the playhead, because its old session was stopped.
 */
function useTranscodeSession(args: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly planned: Planned | null;
  readonly onRestore: () => void;
  readonly onError: (message: string) => void;
}) {
  const latest = useRef(args);
  latest.current = args;
  const [sessions] = useState(() =>
    TranscodeSessions.make((session, options) => {
      const { client, server, onError } = latest.current;
      void client.stopTranscode(server, session, options).then((result) => {
        // On page exit there is no one left to show the outcome to.
        if (Result.isFailure(result) && !options.keepalive) onError(describe(result.failure));
      });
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
type TrackSettings = {
  readonly groups: readonly SettingsGroup[];
  readonly textTrack: TextTrackSource | undefined;
  readonly restore: () => void;
  /** Re-plans a stream the server dropped; false when one just reopened was dropped again. */
  readonly reopen: () => boolean;
};
const noSettings: TrackSettings = {
  groups: [],
  textTrack: undefined,
  restore: () => {},
  reopen: () => false,
};

/**
 * Why a switch runs: a track pick re-plans only when the streamed tracks change; a quality change
 * and a stopped stream (page restore, or dropped by the server) always re-plan what plays, putting
 * its pair back on the server first.
 */
type SwitchReason = "Track" | "Quality" | "PageRestore" | "StreamLost";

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
function useTrackSettings(args: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly planned: Planned | null;
  readonly handle: RefObject<TransportHandle | null>;
  readonly onReplanned: (planned: Planned, resume: Resume) => void;
  readonly onError: (message: string) => void;
}): TrackSettings {
  const { client, server, planned, handle } = args;
  /** Picks the server is known to stream; unset means the part's own selection. */
  const [chosen, setChosen] = useState<{ readonly audio?: string; readonly subtitle?: string }>({});
  const [clientTrack, setClientTrack] = useState<TextTrackSource | null>(null);
  /** Only the newest subtitle request may land; a later pick supersedes one still loading. */
  const request = useRef(0);
  /** Orders server-side switches the same way; see `TrackSwitch`. */
  const [switcher] = useState(TrackSwitch.make);
  const [recovery] = useState(StreamRecovery.make);
  const latest = useRef({ client, server, onError: args.onError });
  latest.current = { client, server, onError: args.onError };

  const showClient = useCallback(async (plan: ClientPlan, label: string) => {
    const ticket = ++request.current;
    const { client: c, server: s, onError } = latest.current;
    const result = await runResult(c.subtitles(s, plan));
    if (ticket !== request.current) return;
    if (Result.isFailure(result)) {
      setClientTrack(null);
      return onError(describe(result.failure));
    }
    const language = plan.stream.languageCode;
    setClientTrack({
      url: URL.createObjectURL(new Blob([result.success], { type: "text/vtt" })),
      label,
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
  useEffect(() => () => switcher.reset(), [switcher, loadedKey]);

  if (!planned) return noSettings;
  const { item, intent, prefs } = planned;
  const textTrack = clientTrack ?? undefined;
  const audio = Streams.choices(Streams.audio(item));
  const subtitles = Streams.choices(Streams.subtitles(item));
  const partId = Streams.partId(item);
  const audioSelected = chosen.audio ?? String(Streams.currentAudio(item)?.id ?? "");
  const subtitleSelected = chosen.subtitle ?? String(Streams.selectedSubtitle(item)?.id ?? "off");
  const subtitleStream = (id: string) =>
    id === "off" ? undefined : subtitles.find((c) => String(c.stream.id) === id);
  const playing: TrackSelection = {
    delivery: prefs.tracks,
    audioId: audioSelected,
    subtitleId: subtitleSelected,
  };

  /** A transcode a newer pick made stale was never attached: stop it now. */
  const discard = (stale: PlaybackIntent) => {
    if (stale.kind !== "Hls" || stale.session === undefined) return;
    void client.stopTranscode(server, stale.session).then((result) => {
      if (Result.isFailure(result)) args.onError(describe(result.failure));
    });
  };

  // Images, music and live streams offer no quality picker (nor any other settings).
  const hasQualityPicker = !(
    intent.kind === "Image" ||
    intent.media !== "video" ||
    (intent.kind === "Hls" && intent.live)
  );

  /**
   * Move playback to `to` (planned with `next`). `commit` records the pick only once the server
   * streams it and no newer pick has started; a failure keeps the playing tracks selected.
   *
   * Every switch saves the complete audio and subtitle pair of `to` through the switcher's queue
   * whenever the server holds another pair: a quality change or page restore (`to` is what plays)
   * thereby puts back what plays before it plans, and no re-plan starts while an earlier write is
   * in flight.
   */
  function switchTo(to: TrackSelection, next: Prefs, reason: SwitchReason, commit: () => void) {
    const replan: Replan = reason === "Track" ? "IfChanged" : "Always";
    // The server holds `to` once the switcher saved it, and planning reads the part's flags.
    const nextItem = Streams.withSelection(item, {
      audioId: to.audioId,
      subtitleId: to.subtitleId,
    });
    // `selectStreams` and planning fail differently; both carry a reader-facing message.
    void switcher
      .run<PlaybackIntent, { readonly message: string }>({
        from: playing,
        to,
        replan,
        ...(partId === undefined
          ? {}
          : {
              persist: (streams) => runResult(client.selectStreams(server, partId, streams)),
            }),
        plan: () => runResult(planFor(client, server, nextItem, next)),
        discard,
      })
      .then((outcome) => {
        switch (outcome.kind) {
          case "Superseded":
            return;
          case "Failed":
            if (reason === "PageRestore")
              return args.onError(
                `${describe(outcome.error)} The stream stopped while this page was hidden and was not restarted, so it cannot start with other audio or subtitles than those shown. ${hasQualityPicker ? "Pick a quality to retry." : "Reload the page to retry."}`,
              );
            if (reason === "StreamLost")
              return args.onError(
                `${describe(outcome.error)} The server ended the stream and it could not be started again. ${hasQualityPicker ? "Pick a quality to retry." : "Close the player and play it again to retry."}`,
              );
            if (reason === "Quality")
              return args.onError(
                `${describe(outcome.error)} Playback continues at the current quality with the current audio and subtitles; pick the quality again to retry.`,
              );
            return args.onError(
              outcome.restoreError === undefined
                ? `${describe(outcome.error)} The current audio and subtitles keep playing; pick again to retry.`
                : `${describe(outcome.error)} The current audio and subtitles keep playing, but the server could not restore them (${describe(outcome.restoreError)}); the next quality change restores them before reloading. Pick again to retry.`,
            );
          case "Replanned":
            // The player kept going (or stayed paused) while the new stream was planned: resume
            // from where it is now, in the same play state.
            args.onReplanned(
              { item: nextItem, intent: outcome.planned, prefs: next },
              resumeFrom(handle),
            );
            return commit();
          case "Kept":
            return commit();
        }
      });
  }

  // The restored page re-plans through the switcher like a quality change, so the server holds
  // what plays (a dropped write may have left another pair) before the new transcode starts.
  const restore = () => switchTo(playing, prefs, "PageRestore", () => {});
  const reopen = () => {
    if (!recovery.reopens()) return false;
    switchTo(playing, prefs, "StreamLost", () => {});
    return true;
  };
  if (!hasQualityPicker) return { groups: [], textTrack, restore, reopen };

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
        switchTo({ ...playing, delivery: tracks, audioId: id }, { ...prefs, tracks }, "Track", () =>
          setChosen((c) => ({ ...c, audio: id })),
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
      onSelect: (id) => {
        const choice = subtitleStream(id);
        const plan = Subtitles.plan(choice?.stream);
        const tracks = Subtitles.delivery(plan, chosen.audio !== undefined);
        // Client-rendered and Off keep the current stream when no transcode is involved; a new
        // burned-in subtitle always re-plans onto a fresh session.
        switchTo(
          { ...playing, delivery: tracks, subtitleId: id },
          { ...prefs, tracks },
          "Track",
          () => {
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
    choices: Quality.presets.map((q) => ({ id: Quality.id(q), label: Quality.label(q) })),
    selected: Quality.id(prefs.quality),
    onSelect: (id) => {
      const quality = Quality.presets.find((q) => Quality.id(q) === id);
      if (quality) switchTo(playing, { ...prefs, quality }, "Quality", () => {});
    },
  });
  return { groups, textTrack, restore, reopen };
}

const noticeCard =
  "bg-popover text-popover-foreground flex items-center justify-between gap-3 rounded-xl border px-4 py-3 text-sm shadow-lg";

function PlayerNotice(props: { readonly message: string | null; readonly onDismiss: () => void }) {
  return props.message ? (
    <div className={noticeCard} role="alert">
      <span>{props.message}</span>
      <Button type="button" variant="ghost" size="sm" onClick={props.onDismiss}>
        Dismiss
      </Button>
    </div>
  ) : null;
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
  readonly planned: Planned;
  readonly onClose: () => void;
  /** Resolves to why the item could not start; `leaving` runs right before it replaces this one. */
  readonly onPlayNext: (item: MediaItem, leaving: () => void) => Promise<string | undefined>;
  /** After the final `stopped` report lands, so Continue Watching reflects this session. */
  readonly onProgressSaved: () => void;
}) {
  const { client, server } = props;
  const [planned, setPlanned] = useState(props.planned);
  // Opening an item plays it from its resume point.
  const [start, setStart] = useState<Resume>({
    atSeconds: (props.planned.item.viewOffset ?? 0) / 1000,
    autoplay: true,
  });
  const [notice, setNotice] = useState<string | null>(null);
  const [next, setNext] = useState<MediaItem | undefined>(undefined);
  const [autoPlay, setAutoPlay] = useState(Storage.autoPlay);
  const handle = useRef<TransportHandle>(null);
  const { item, intent } = planned;
  // A re-plan swaps in the item with its new stream pair; the episode itself never changes here.
  const opened = props.planned.item;
  const progress = useProgress(client, server, item, setNotice);
  const onReplanned = (replanned: Planned, resume: Resume) => {
    setPlanned(replanned);
    setStart(resume);
  };
  const settings = useTrackSettings({
    client,
    server,
    planned,
    handle,
    onReplanned,
    onError: setNotice,
  });
  useTranscodeSession({
    client,
    server,
    planned,
    onRestore: settings.restore,
    onError: setNotice,
  });

  useEffect(() => {
    if (opened.type !== "episode") return;
    let cancelled = false;
    // Next in the season, else the first episode of the next season.
    runResult(resolveUpNext(opened, (ratingKey) => client.children(server, ratingKey))).then(
      (result) => {
        if (cancelled) return;
        if (Result.isSuccess(result)) setNext(result.success);
        else setNotice(`Up Next is unavailable: ${describe(result.failure)}`);
      },
    );
    return () => {
      cancelled = true;
    };
  }, [client, server, opened]);

  const live = useLiveChannel({
    client,
    server,
    live: planned.live,
    onRetune: async (channel) => {
      const outcome = await retuned(client, server, channel, (stream) =>
        prepareLive(client, server, channel.channel, stream),
      );
      if (typeof outcome === "string") return outcome;
      onReplanned(outcome, { atSeconds: 0, autoplay: true });
      return undefined;
    },
    onError: setNotice,
  });

  const finish = () => void progress.stop().then(props.onProgressSaved);

  async function playNext(following: MediaItem) {
    const failure = await props.onPlayNext(following, finish);
    if (failure !== undefined)
      setNotice(`Could not start ${following.title}: ${failure} Choose Play Now to try again.`);
  }

  const credits = Markers.of(item).find((m) => m.kind === "credits");
  const code = next ? Library.episodeCode(next) : undefined;
  const upNext: UpNextPrompt | undefined = next
    ? {
        title: code ? `${code} · ${next.title}` : next.title,
        ...(next.grandparentTitle ? { detail: next.grandparentTitle } : {}),
        ...(credits ? { fromMs: credits.startMs } : {}),
        ...(autoPlay ? { autoplaySeconds: UpNext.autoplaySeconds } : {}),
        onPlay: () => void playNext(next),
      }
    : undefined;

  const art = artwork(server, item);
  return (
    <Transport
      intent={intent}
      {...(live?.view ?? heading(item))}
      {...(art ? { artworkUrl: art } : {})}
      startAtSeconds={start.atSeconds}
      autoplay={start.autoplay}
      drift={{ kind: "Solo" }}
      handle={handle}
      settings={settings.groups}
      toggles={
        intent.kind === "Image" || (intent.kind === "Hls" && intent.live)
          ? []
          : [
              {
                label: "Auto Play",
                on: autoPlay,
                onChange: (on) => {
                  Storage.saveAutoPlay(on);
                  setAutoPlay(on);
                },
              },
            ]
      }
      {...(settings.textTrack ? { textTrack: settings.textTrack } : {})}
      skips={skips(item)}
      {...(upNext ? { upNext } : {})}
      onSample={live?.onSample ?? progress.onSample}
      onStreamLost={live?.onStreamLost ?? settings.reopen}
      onSeek={() => {}}
      onPlayPause={() => {}}
      onClose={() => {
        finish();
        props.onClose();
      }}
    >
      <OverPicture>
        <PlayerNotice message={notice} onDismiss={() => setNotice(null)} />
      </OverPicture>
    </Transport>
  );
}

export function TogetherSession(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly session: Session;
  readonly room: RoomData;
  readonly sync: SyncPlaySession;
  readonly item: MediaItem;
  readonly probe: PositionProbe;
  /** Close the player and stay in the room, to rejoin from Home. */
  readonly onClose: () => void;
  /** Give up the seat; a host's room ends for everyone. */
  readonly onLeave: () => void;
  readonly onProgressSaved: () => void;
}) {
  const { client, server, sync, probe } = props;
  const view = useRoom(sync, props.room, props.session);
  const handle = useRef<TransportHandle>(null);
  const [planned, setPlanned] = useState<Planned | null>(null);
  // The player loads paused behind the lobby; the room's commands decide when it plays.
  const [start, setStart] = useState<Resume>({ atSeconds: 0, autoplay: false });
  const [notice, setNotice] = useState<string | null>(null);
  const [picking, setPicking] = useState(false);
  /** Friends invited since the room was opened; the room itself lists the ones before. */
  const [invited, setInvited] = useState<
    readonly { readonly id: number; readonly title: string }[]
  >([]);
  const members = [
    ...props.room.users,
    ...invited.filter((friend) => !props.room.users.some((user) => user.id === friend.id)),
  ];
  const live = view.phase === "live";
  const item = planned?.item ?? props.item;
  const progress = useProgress(client, server, item, setNotice);
  const onReplanned = (replanned: Planned, resume: Resume) => {
    setPlanned(replanned);
    setStart(resume);
  };
  const settings = useTrackSettings({
    client,
    server,
    planned,
    handle,
    onReplanned,
    onError: setNotice,
  });
  useTranscodeSession({
    client,
    server,
    planned,
    onRestore: settings.restore,
    onError: setNotice,
  });

  useEffect(() => {
    probe.current = () => handle.current?.positionMs();
    return () => {
      probe.current = () => undefined;
    };
  }, [probe]);

  // Plan right away: the player buffers behind the lobby, and its buffer is what `Set.ready` says.
  useEffect(() => {
    if (planned) return;
    let cancelled = false;
    runResult(prepare(client, server, props.item)).then((result) => {
      if (cancelled) return;
      if (Result.isSuccess(result)) setPlanned(result.success);
      else setNotice(describe(result.failure));
    });
    return () => {
      cancelled = true;
    };
  }, [planned, client, server, props.item]);

  const ready = useReadyPublisher(sync, view.connected, setNotice);
  const rejoin = useReconnect(sync, setNotice);

  const act = (effect: ReturnType<SyncPlaySession["seek"]>) =>
    runResult(effect).then((result) =>
      setNotice(Result.isFailure(result) ? describe(result.failure) : null),
    );

  function exit(then: () => void) {
    void progress.stop().then(props.onProgressSaved);
    then();
  }

  const disconnected = view.connected ? null : (
    <div className={noticeCard} role="status">
      <span>
        Disconnected from the room. Playback continues locally; reconnect to sync with it again.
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
      <PlayerNotice message={notice} onDismiss={() => setNotice(null)} />
      {disconnected}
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
  const lobby =
    live && planned ? null : (
      <main className="flex min-w-0 flex-1 flex-col gap-4 p-4 pb-24 md:pb-8">
        {banner}
        <Room
          title={title}
          {...(detail ? { subtitle: detail.text } : {})}
          badges={[Facts.typeLabel(item.type), ...meta.slice(0, 2), ...(rating ? [rating] : [])]}
          {...(poster ? { posterUrl: poster } : {})}
          {...(backdrop ? { backdropUrl: backdrop } : {})}
          seats={view.seats}
          people={People.of(
            members.map((member) => {
              const you = member.id === props.session.user.id;
              return { name: you ? props.session.user.title : member.title, you };
            }),
            view.seats,
          )}
          isHost={view.isHost}
          onStart={() => act(sync.setPaused(false, 0))}
          onLeave={() => exit(props.onLeave)}
          link={link}
          onInviteFriends={() => setPicking(true)}
        />
        {!planned ? (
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
      </main>
    );
  if (!planned) return lobby;

  const art = artwork(server, item);
  return (
    <>
      <Transport
        intent={planned.intent}
        {...heading(item)}
        subtitle={`Watching together · ${view.seats.length} in room`}
        {...(art ? { artworkUrl: art } : {})}
        startAtSeconds={start.atSeconds}
        autoplay={start.autoplay}
        {...(view.command ? { command: view.command } : {})}
        drift={view.drift}
        seats={view.seats}
        roomPanel={
          <RoomPanel
            seats={view.seats}
            link={link}
            onLeave={() => exit(props.onLeave)}
            {...(view.isHost ? { invite: inviteFriends } : {})}
          />
        }
        handle={handle}
        settings={settings.groups}
        {...(settings.textTrack ? { textTrack: settings.textTrack } : {})}
        skips={skips(item)}
        onSample={progress.onSample}
        onStreamLost={settings.reopen}
        onReadiness={ready.report}
        onSeek={(ms) => act(sync.seek(ms))}
        onPlayPause={(paused, ms) => act(sync.setPaused(paused, ms))}
        onClose={() => exit(props.onClose)}
        hidden={lobby !== null}
      >
        {lobby ? null : <OverPicture>{banner}</OverPicture>}
      </Transport>
      {lobby}
    </>
  );
}

/**
 * Rejoins a room whose link dropped; the room's replayed state then moves the player. Leaving the
 * page abandons an attempt still under way, so it never takes a seat nobody is in.
 */
function useReconnect(sync: SyncPlaySession, onNotice: (message: string | null) => void) {
  const [reconnecting, setReconnecting] = useState(false);
  const leaving = useRef<AbortController | null>(null);
  useEffect(() => () => leaving.current?.abort(), [sync]);
  async function reconnect() {
    const abort = new AbortController();
    leaving.current = abort;
    setReconnecting(true);
    onNotice(null);
    const result = await runCancellable(sync.reconnect(), abort.signal);
    if (result === undefined) return;
    setReconnecting(false);
    if (Result.isFailure(result))
      onNotice(`${describe(result.failure)} Playback continues here without the room.`);
  }
  return { reconnecting, reconnect };
}

/**
 * Publishes the player's buffer readiness as SyncPlay `Set.ready`, once per change. Each room
 * gets a fresh publisher, and a reconnect re-sends the current readiness to the new link.
 */
function useReadyPublisher(
  sync: SyncPlaySession,
  connected: boolean,
  onError: (message: string) => void,
) {
  const latestOnError = useRef(onError);
  latestOnError.current = onError;
  const publisher = useMemo(
    () =>
      ReadyPublisher.make({
        isOpen: () => sync.isOpen(),
        send: (ready) => runResult(sync.setReady(ready)),
        onError: (error) => latestOnError.current(describe(error)),
      }),
    [sync],
  );
  useEffect(() => {
    if (connected) publisher.relink();
  }, [publisher, connected]);
  return publisher;
}
