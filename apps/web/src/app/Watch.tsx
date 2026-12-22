import { Effect, Result } from "effect";
import { type RefObject, useCallback, useEffect, useMemo, useRef, useState } from "react";
import type { Session } from "../client/auth";
import { browserMediaEnvironment } from "../client/browser";
import { Format } from "../client/format";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { type PlaybackIntent, Quality, type TrackDelivery } from "../client/playback";
import { Progress, type ProgressEvent, type ProgressState } from "../client/progress";
import { Markers, resolveUpNext, Streams } from "../client/streams";
import { type SubtitlePlan, Subtitles } from "../client/subtitles";
import { ReadyPublisher } from "../client/syncplay/readiness";
import type { SyncPlaySession } from "../client/syncplay/session";
import type { Room as RoomData } from "../client/together";
import {
  type CopyOutcome,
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
import { Spinner } from "./Loading";
import { onPageExit } from "./pageExit";
import { InviteFriends } from "./People";
import { Route } from "./router";
import { describe, runResult } from "./run";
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

function planFor(client: WebClient, server: VerifiedServer, item: MediaItem, prefs: Prefs) {
  // Timelines start at zero; Transport seeks to the resume point so room positions stay absolute.
  return client.plan(server, item, browserMediaEnvironment(), {
    offsetSeconds: 0,
    viewport: viewport(),
    quality: prefs.quality,
    tracks: prefs.tracks,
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
  return full.pipe(
    Effect.flatMap((loaded) => {
      const prefs = initialPrefs(loaded);
      return planFor(client, server, loaded, prefs).pipe(
        Effect.map((intent): Planned => ({ item: loaded, intent, prefs })),
      );
    }),
  );
}

function artwork(server: VerifiedServer, item: MediaItem) {
  return item.thumb ? Library.imageUrl(server, item.thumb, 600, 600) : undefined;
}

/** The player's metadata line, e.g. `1957 · 1h 36m`. Plex durations are milliseconds. */
function meta(item: MediaItem): readonly string[] {
  const code = Library.episodeCode(item);
  return [
    ...(item.grandparentTitle === undefined ? [] : [item.grandparentTitle]),
    ...(code === undefined ? [] : [code]),
    ...(item.year === undefined || code !== undefined ? [] : [String(item.year)]),
    ...(item.duration === undefined ? [] : [Format.duration(item.duration)]),
  ];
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
};
const noSettings: TrackSettings = { groups: [], textTrack: undefined, restore: () => {} };

/**
 * Why a switch runs: a track pick re-plans only when the streamed tracks change; a quality change
 * and a page restore always re-plan what plays, putting its pair back on the server first.
 */
type SwitchReason = "Track" | "Quality" | "PageRestore";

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
    const selected = Streams.selectedSubtitle(loadedItem);
    const plan = Subtitles.plan(selected);
    if (plan.kind !== "Client") return;
    const label =
      Streams.choices(Streams.subtitles(loadedItem)).find((c) => c.stream.id === plan.stream.id)
        ?.label ?? Streams.label(plan.stream);
    void showClient(plan, label);
    return () => {
      request.current++;
    };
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
  if (!hasQualityPicker) return { groups: [], textTrack, restore };

  const groups: SettingsGroup[] = [];
  if (partId !== undefined && audio.length > 1)
    groups.push({
      id: "audio",
      label: "Audio",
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
        { id: "off", label: "Off" },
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
  return { groups, textTrack, restore };
}

function PlayerNotice(props: { readonly message: string | null; readonly onDismiss: () => void }) {
  return props.message ? (
    <p className="web-notice" role="alert">
      {props.message}{" "}
      <button type="button" className="mpx-button" data-variant="ghost" onClick={props.onDismiss}>
        Dismiss
      </button>
    </p>
  ) : null;
}

export function SoloPlayer(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly planned: Planned;
  readonly onClose: () => void;
  readonly onPlayNext: (item: MediaItem) => void;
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

  function leave(then: () => void) {
    void progress.stop().then(props.onProgressSaved);
    then();
  }

  const credits = Markers.of(item).find((m) => m.kind === "credits");
  const code = next ? Library.episodeCode(next) : undefined;
  const upNext: UpNextPrompt | undefined = next
    ? {
        title: code ? `${code} · ${next.title}` : next.title,
        ...(next.grandparentTitle ? { detail: next.grandparentTitle } : {}),
        ...(credits ? { fromMs: credits.startMs } : {}),
        autoplaySeconds: UpNext.autoplaySeconds,
        onPlay: () => leave(() => props.onPlayNext(next)),
      }
    : undefined;

  const art = artwork(server, item);
  return (
    <Transport
      intent={intent}
      title={item.title}
      meta={meta(item)}
      {...(art ? { artworkUrl: art } : {})}
      startAtSeconds={start.atSeconds}
      autoplay={start.autoplay}
      drift={{ kind: "Solo" }}
      handle={handle}
      settings={settings.groups}
      {...(settings.textTrack ? { textTrack: settings.textTrack } : {})}
      skips={skips(item)}
      {...(upNext ? { upNext } : {})}
      onSample={progress.onSample}
      onSeek={() => {}}
      onPlayPause={() => {}}
      onClose={() => leave(props.onClose)}
    >
      <PlayerNotice message={notice} onDismiss={() => setNotice(null)} />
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
  /** Plex user IDs in the room: the ones it was created with, plus friends invited since. */
  const [members, setMembers] = useState<ReadonlySet<number>>(
    () => new Set(props.room.users.map((u) => u.id)),
  );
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

  const act = (effect: ReturnType<SyncPlaySession["seek"]>) =>
    runResult(effect).then((result) =>
      setNotice(Result.isFailure(result) ? describe(result.failure) : null),
    );

  function exit(then: () => void) {
    void progress.stop().then(props.onProgressSaved);
    then();
  }

  const banner = notice ? (
    <PlayerNotice message={notice} onDismiss={() => setNotice(null)} />
  ) : !view.connected ? (
    <p className="web-notice" role="status">
      Disconnected from the room. Playback continues locally; leave and rejoin to resync.
    </p>
  ) : null;

  const roomUrl = Route.href({ kind: "Room", roomId: props.room.id }, window.location.origin);
  const link = { url: roomUrl, copy: () => copyText(roomUrl) };
  const inviteFriends = (onDone: () => void) => (
    <InviteFriends
      client={client}
      session={props.session}
      roomId={props.room.id}
      members={members}
      onInvited={(users) => setMembers((current) => new Set([...current, ...users]))}
      onDone={onDone}
    />
  );
  const lobby =
    live && planned ? null : (
      <div
        role="dialog"
        aria-label="Watch Together"
        aria-modal="true"
        className="bg-background fixed inset-0 z-50 flex flex-col items-center justify-center overflow-y-auto p-4"
      >
        <div className="flex w-full max-w-4xl flex-col gap-4">
          {banner}
          <Room
            title={item.title}
            seats={view.seats}
            isHost={view.isHost}
            onStart={() => act(sync.setPaused(false, 0))}
            onLeave={() => exit(props.onLeave)}
            link={link}
            onInviteFriends={() => setPicking(true)}
          />
          {view.isHost && picking ? (
            <div className="frost shadow-glass mx-auto w-full max-w-lg rounded-2xl border bg-(--glass-card) p-6">
              {inviteFriends(() => setPicking(false))}
            </div>
          ) : null}
          {!planned ? (
            <div className="flex justify-center py-2">
              <Spinner label="Preparing playback" />
            </div>
          ) : null}
        </div>
      </div>
    );
  if (!planned) return lobby;

  const art = artwork(server, item);
  return (
    <>
      <Transport
        intent={planned.intent}
        title={item.title}
        meta={meta(item)}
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
        onReadiness={ready.report}
        onSeek={(ms) => act(sync.seek(ms))}
        onPlayPause={(paused, ms) => act(sync.setPaused(paused, ms))}
        onClose={() => exit(props.onClose)}
      >
        {lobby ? null : banner}
      </Transport>
      {lobby}
    </>
  );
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
