import { Effect, Result } from "effect";
import { type RefObject, useCallback, useEffect, useRef, useState } from "react";
import type { Session } from "../client/auth";
import { browserMediaEnvironment } from "../client/browser";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { type PlaybackIntent, Quality, type TrackDelivery } from "../client/playback";
import { Progress, type ProgressEvent, type ProgressState } from "../client/progress";
import { Markers, nextEpisode, Streams } from "../client/streams";
import type { SyncPlaySession } from "../client/syncplay/session";
import type { Room as RoomData } from "../client/together";
import {
  type PlaybackSample,
  Room,
  type SettingsGroup,
  Sheet,
  type SkipPrompt,
  Transport,
  type TransportHandle,
  type UpNextPrompt,
} from "../components/ui";
import { describe, runResult } from "./run";
import { useRoom } from "./useRoom";

export type Planned = { readonly item: MediaItem; readonly intent: PlaybackIntent };

/** Mutable hook the SyncPlay session reads to measure real player drift. */
export type PositionProbe = { current: () => number | undefined };

/** The viewer's quality ceiling and track delivery; changing either re-plans playback. */
type Prefs = { readonly quality: Quality; readonly tracks: TrackDelivery };
const defaultPrefs: Prefs = { quality: Quality.original, tracks: { kind: "ServerDefault" } };

const viewport = () => ({
  width: window.innerWidth * devicePixelRatio,
  height: window.innerHeight * devicePixelRatio,
});

export function planFor(
  client: WebClient,
  server: VerifiedServer,
  item: MediaItem,
  prefs: Prefs = defaultPrefs,
) {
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
    Effect.flatMap((loaded) =>
      planFor(client, server, loaded).pipe(
        Effect.map((intent): Planned => ({ item: loaded, intent })),
      ),
    ),
  );
}

function artwork(server: VerifiedServer, item: MediaItem) {
  return item.thumb ? Library.imageUrl(server, item.thumb, 600, 600) : undefined;
}

/** The player's metadata line, e.g. `1957 · 96 min`. Plex durations are milliseconds. */
function meta(item: MediaItem): readonly string[] {
  const code = Library.episodeCode(item);
  return [
    ...(item.grandparentTitle === undefined ? [] : [item.grandparentTitle]),
    ...(code === undefined ? [] : [code]),
    ...(item.year === undefined || code !== undefined ? [] : [String(item.year)]),
    ...(item.duration === undefined ? [] : [`${Math.round(item.duration / 60_000)} min`]),
  ];
}

function skips(item: MediaItem): readonly SkipPrompt[] {
  return Markers.of(item).map((m) => ({
    label: m.kind === "intro" ? "Skip Intro" : "Skip Credits",
    startMs: m.startMs,
    endMs: m.endMs,
  }));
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
  return { onSample, stop };
}

/**
 * Audio, subtitle and quality pickers for the settings popover. A choice persists the part's
 * stream selection on the server, then re-plans playback at the current position.
 */
function useTrackSettings(args: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly planned: Planned | null;
  readonly handle: RefObject<TransportHandle | null>;
  readonly onReplanned: (planned: Planned, atSeconds: number) => void;
  readonly onError: (message: string) => void;
}): readonly SettingsGroup[] {
  const { client, server, planned, handle } = args;
  const [prefs, setPrefs] = useState<Prefs>(defaultPrefs);
  const [chosen, setChosen] = useState<{ readonly audio?: string; readonly subtitle?: string }>({});
  if (!planned) return [];
  const { item, intent } = planned;
  if (intent.kind === "Image" || intent.media !== "video" || (intent.kind === "Hls" && intent.live))
    return [];

  const audio = Streams.audio(item);
  const subtitles = Streams.subtitles(item);
  const partId = Streams.partId(item);
  const audioSelected = chosen.audio ?? String(Streams.current(audio)?.id ?? "");
  const subtitleSelected =
    chosen.subtitle ?? String(subtitles.find((s) => s.selected === true)?.id ?? "off");

  async function replan(
    next: Prefs,
    streams?: { readonly audioStreamID?: number; readonly subtitleStreamID?: number },
  ) {
    const atSeconds = (handle.current?.positionMs() ?? 0) / 1000;
    if (streams && partId !== undefined) {
      const saved = await runResult(client.selectStreams(server, partId, streams));
      if (Result.isFailure(saved)) return args.onError(describe(saved.failure));
    }
    const result = await runResult(planFor(client, server, item, next));
    if (Result.isFailure(result)) return args.onError(describe(result.failure));
    setPrefs(next);
    args.onReplanned({ item, intent: result.success }, atSeconds);
  }

  const groups: SettingsGroup[] = [];
  if (partId !== undefined && audio.length > 1)
    groups.push({
      id: "audio",
      label: "Audio",
      choices: audio.map((s) => ({ id: String(s.id), label: Streams.label(s) })),
      selected: audioSelected,
      onSelect: (id) => {
        setChosen((c) => ({ ...c, audio: id }));
        const subtitleMode = subtitleSelected === "off" ? "off" : "burn";
        void replan(
          { ...prefs, tracks: { kind: "Transcoded", subtitles: subtitleMode } },
          {
            audioStreamID: Number(id),
          },
        );
      },
    });
  if (partId !== undefined && subtitles.length > 0)
    groups.push({
      id: "subtitles",
      label: "Subtitles",
      choices: [
        { id: "off", label: "Off" },
        ...subtitles.map((s) => ({ id: String(s.id), label: Streams.label(s) })),
      ],
      selected: subtitleSelected,
      onSelect: (id) => {
        setChosen((c) => ({ ...c, subtitle: id }));
        void replan(
          { ...prefs, tracks: { kind: "Transcoded", subtitles: id === "off" ? "off" : "burn" } },
          { subtitleStreamID: id === "off" ? 0 : Number(id) },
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
      if (quality) void replan({ ...prefs, quality });
    },
  });
  return groups;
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
  const [startAt, setStartAt] = useState((props.planned.item.viewOffset ?? 0) / 1000);
  const [notice, setNotice] = useState<string | null>(null);
  const [next, setNext] = useState<MediaItem | undefined>(undefined);
  const handle = useRef<TransportHandle>(null);
  const { item, intent } = planned;
  const progress = useProgress(client, server, item, setNotice);
  const settings = useTrackSettings({
    client,
    server,
    planned,
    handle,
    onReplanned: (replanned, atSeconds) => {
      setPlanned(replanned);
      setStartAt(atSeconds);
    },
    onError: setNotice,
  });

  const season = item.type === "episode" ? item.parentRatingKey : undefined;
  useEffect(() => {
    if (season === undefined) return;
    let cancelled = false;
    runResult(client.children(server, season)).then((result) => {
      if (cancelled) return;
      if (Result.isSuccess(result)) setNext(nextEpisode(result.success, item));
      else setNotice(`Up Next is unavailable: ${describe(result.failure)}`);
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, season, item]);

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
      startAtSeconds={startAt}
      drift={{ kind: "Solo" }}
      handle={handle}
      settings={settings}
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
  readonly onLeave: () => void;
  readonly onProgressSaved: () => void;
}) {
  const { client, server, sync, probe } = props;
  const view = useRoom(sync, props.room, props.session);
  const handle = useRef<TransportHandle>(null);
  const [planned, setPlanned] = useState<Planned | null>(null);
  const [startAt, setStartAt] = useState(0);
  const [notice, setNotice] = useState<string | null>(null);
  const [chatOpen, setChatOpen] = useState(false);
  const live = view.phase === "live";
  const item = planned?.item ?? props.item;
  const progress = useProgress(client, server, item, setNotice);
  const settings = useTrackSettings({
    client,
    server,
    planned,
    handle,
    onReplanned: (replanned, atSeconds) => {
      setPlanned(replanned);
      setStartAt(atSeconds);
    },
    onError: setNotice,
  });

  useEffect(() => {
    probe.current = () => handle.current?.positionMs();
    return () => {
      probe.current = () => undefined;
    };
  }, [probe]);

  useEffect(() => {
    if (!live || planned) return;
    let cancelled = false;
    runResult(prepare(client, server, props.item)).then((result) => {
      if (cancelled) return;
      if (Result.isSuccess(result)) setPlanned(result.success);
      else setNotice(describe(result.failure));
    });
    return () => {
      cancelled = true;
    };
  }, [live, planned, client, server, props.item]);

  const act = (effect: ReturnType<SyncPlaySession["seek"]>) =>
    runResult(effect).then((result) =>
      setNotice(Result.isFailure(result) ? describe(result.failure) : null),
    );

  function leave() {
    void progress.stop().then(props.onProgressSaved);
    props.onLeave();
  }

  const banner = notice ? (
    <PlayerNotice message={notice} onDismiss={() => setNotice(null)} />
  ) : !view.connected ? (
    <p className="web-notice" role="status">
      Disconnected from the room. Playback continues locally; leave and rejoin to resync.
    </p>
  ) : null;

  if (!live || !planned)
    return (
      <Sheet open title="Watch Together" placement="bottom" onClose={leave}>
        {banner}
        <Room
          title={item.title}
          roomId={props.room.id}
          phase="lobby"
          seats={view.seats}
          you={sync.username}
          isHost={view.isHost}
          messages={view.messages}
          bursts={view.bursts}
          chatOpen
          onReady={(ready) => act(sync.setReady(ready))}
          onStart={() => act(sync.setPaused(false, 0))}
          onSend={(body) => act(sync.sendChat(body))}
          onBurstDone={view.removeBurst}
          onLeave={leave}
        />
        {live && !planned ? <p className="web-muted">Preparing playback…</p> : null}
      </Sheet>
    );

  const art = artwork(server, item);
  return (
    <Transport
      intent={planned.intent}
      title={item.title}
      meta={meta(item)}
      subtitle={`Watching together · ${view.seats.length} in room`}
      {...(art ? { artworkUrl: art } : {})}
      startAtSeconds={startAt}
      {...(view.command ? { command: view.command } : {})}
      drift={view.drift}
      seats={view.seats}
      chatOpen={chatOpen}
      handle={handle}
      settings={settings}
      skips={skips(item)}
      onSample={progress.onSample}
      onSeek={(ms) => act(sync.seek(ms))}
      onPlayPause={(paused, ms) => act(sync.setPaused(paused, ms))}
      onReact={(emoji) => act(sync.react(emoji))}
      onToggleChat={() => setChatOpen((open) => !open)}
      onClose={leave}
    >
      {banner}
      <Room
        title={item.title}
        roomId={props.room.id}
        phase="live"
        seats={view.seats}
        you={sync.username}
        isHost={view.isHost}
        messages={view.messages}
        bursts={view.bursts}
        chatOpen={chatOpen}
        onReady={(ready) => act(sync.setReady(ready))}
        onStart={() => {}}
        onSend={(body) => act(sync.sendChat(body))}
        onBurstDone={view.removeBurst}
        onLeave={leave}
      />
    </Transport>
  );
}
