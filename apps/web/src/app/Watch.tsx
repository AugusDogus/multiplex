import { Result } from "effect";
import { useEffect, useRef, useState } from "react";
import type { Session } from "../client/auth";
import { browserMediaEnvironment } from "../client/browser";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import type { PlaybackIntent } from "../client/playback";
import type { SyncPlaySession } from "../client/syncplay/session";
import type { Room as RoomData } from "../client/together";
import { Room, Sheet, Transport, type TransportHandle } from "../components/ui";
import { describe, runResult } from "./run";
import { useRoom } from "./useRoom";

export type Planned = { readonly item: MediaItem; readonly intent: PlaybackIntent };

/** Mutable hook the SyncPlay session reads to measure real player drift. */
export type PositionProbe = { current: () => number | undefined };

const viewport = () => ({
  width: window.innerWidth * devicePixelRatio,
  height: window.innerHeight * devicePixelRatio,
});

export function planFor(client: WebClient, server: VerifiedServer, item: MediaItem) {
  // Timelines start at zero; Transport seeks to the resume point so room positions stay absolute.
  return client.plan(server, item, browserMediaEnvironment(), {
    offsetSeconds: 0,
    viewport: viewport(),
  });
}

function artwork(server: VerifiedServer, item: MediaItem) {
  return item.thumb ? Library.imageUrl(server, item.thumb, 600, 600) : undefined;
}

/** The player's metadata line, e.g. `1957 · 96 min`. Plex durations are milliseconds. */
function meta(item: MediaItem): readonly string[] {
  return [
    ...(item.year === undefined ? [] : [String(item.year)]),
    ...(item.duration === undefined ? [] : [`${Math.round(item.duration / 60_000)} min`]),
  ];
}

export function SoloPlayer(props: {
  readonly server: VerifiedServer;
  readonly planned: Planned;
  readonly onClose: () => void;
}) {
  const { item, intent } = props.planned;
  const art = artwork(props.server, item);
  return (
    <Transport
      intent={intent}
      title={item.title}
      meta={meta(item)}
      {...(art ? { artworkUrl: art } : {})}
      startAtSeconds={(item.viewOffset ?? 0) / 1000}
      drift={{ kind: "Solo" }}
      onSeek={() => {}}
      onPlayPause={() => {}}
      onClose={props.onClose}
    />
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
}) {
  const { client, server, sync, item, probe } = props;
  const view = useRoom(sync, props.room, props.session);
  const handle = useRef<TransportHandle>(null);
  const [intent, setIntent] = useState<PlaybackIntent | null>(null);
  const [notice, setNotice] = useState<string | null>(null);
  const [chatOpen, setChatOpen] = useState(false);
  const live = view.phase === "live";

  useEffect(() => {
    probe.current = () => handle.current?.positionMs();
    return () => {
      probe.current = () => undefined;
    };
  }, [probe]);

  useEffect(() => {
    if (!live || intent) return;
    let cancelled = false;
    runResult(planFor(client, server, item)).then((result) => {
      if (cancelled) return;
      if (Result.isSuccess(result)) setIntent(result.success);
      else setNotice(describe(result.failure));
    });
    return () => {
      cancelled = true;
    };
  }, [live, intent, client, server, item]);

  const act = (effect: ReturnType<SyncPlaySession["seek"]>) =>
    runResult(effect).then((result) =>
      setNotice(Result.isFailure(result) ? describe(result.failure) : null),
    );

  const banner = notice ? (
    <p className="web-notice" role="alert">
      {notice}
    </p>
  ) : !view.connected ? (
    <p className="web-notice" role="status">
      Disconnected from the room. Playback continues locally; leave and rejoin to resync.
    </p>
  ) : null;

  if (!live || !intent)
    return (
      <Sheet open title="Watch Together" placement="bottom" onClose={props.onLeave}>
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
          onLeave={props.onLeave}
        />
        {live && !intent ? <p className="web-muted">Preparing playback…</p> : null}
      </Sheet>
    );

  const art = artwork(server, item);
  return (
    <Transport
      intent={intent}
      title={item.title}
      meta={meta(item)}
      subtitle={`Watching together · ${view.seats.length} in room`}
      {...(art ? { artworkUrl: art } : {})}
      startAtSeconds={0}
      {...(view.command ? { command: view.command } : {})}
      drift={view.drift}
      seats={view.seats}
      chatOpen={chatOpen}
      handle={handle}
      onSeek={(ms) => act(sync.seek(ms))}
      onPlayPause={(paused, ms) => act(sync.setPaused(paused, ms))}
      onReact={(emoji) => act(sync.react(emoji))}
      onToggleChat={() => setChatOpen((open) => !open)}
      onClose={props.onLeave}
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
        onLeave={props.onLeave}
      />
    </Transport>
  );
}
