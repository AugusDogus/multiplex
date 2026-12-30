/** Music, which plays on while the viewer browses: what plays, and what comes after it. */
import { Effect, Result } from "effect";
import { useEffect, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { PlayQueue, type QueueEnd } from "../client/playQueue";
import { Problem } from "../client/problem";
import type { Ready } from "./catalogCache";
import { runResult } from "./run";
import type { Notices } from "./useNotice";
import { type Planned, prepare } from "./Watch";

type Stream =
  | { readonly kind: "Opening" }
  | { readonly kind: "Open"; readonly planned: Planned }
  | { readonly kind: "Failed"; readonly problem: Problem };

export type Playing = {
  readonly client: WebClient;
  /** Where it plays from, which stays the same when the viewer looks at another server. */
  readonly server: VerifiedServer;
  readonly queue: PlayQueue;
  readonly song: MediaItem;
  readonly stream: Stream;
  /** Another number for every song started, also when the same one starts again. */
  readonly turn: number;
};

const addedShownMs = 3_000;

export function useMusic({ client, session, catalog }: Ready, notices: Notices) {
  const [playing, setPlaying] = useState<Playing | undefined>(undefined);
  /** What plays right now, for an answer that arrives after it may have changed. */
  const latest = useRef(playing);
  const turns = useRef(0);
  /** What the queue just took in, for a moment. */
  const [added, setAdded] = useState<string | undefined>(undefined);
  const addedTimer = useRef<number | undefined>(undefined);
  useEffect(() => () => window.clearTimeout(addedTimer.current), []);
  /** The next song, made ready while this one ends. */
  const ahead = useRef<{ readonly song: MediaItem; readonly stream: Promise<Stream> }>(undefined);

  function show(next: Playing | undefined) {
    latest.current = next;
    setPlaying(next);
  }

  const open = async (from: Pick<Playing, "client" | "server">, song: MediaItem) => {
    const result = await runResult(prepare(from.client, from.server, song));
    return Result.isSuccess(result)
      ? ({ kind: "Open", planned: result.success } as const)
      : ({
          kind: "Failed",
          problem: Problem.of(result.failure, { before: `${song.title} could not start.` }),
        } as const);
  };

  /** Ends a stream that nobody will hear. */
  const discard = ({ client: from, server }: Playing, stream: Stream) => {
    const intent = stream.kind === "Open" ? stream.planned.intent : undefined;
    if (intent?.kind === "Hls" && intent.session !== undefined)
      void from.stopTranscode(server, intent.session);
  };

  async function start(from: Pick<Playing, "client" | "server">, queue: PlayQueue) {
    const song = PlayQueue.current(queue);
    if (song === undefined) return;
    const { client: by, server } = from;
    const turn = ++turns.current;
    const next = { client: by, server, queue, song, turn };
    show({ ...next, stream: { kind: "Opening" } });
    const prepared = ahead.current;
    ahead.current = undefined;
    if (prepared !== undefined && prepared.song !== song)
      void prepared.stream.then((stream) => discard({ ...next, stream }, stream));
    const stream = await (prepared?.song === song ? prepared.stream : open(from, song));
    const now = latest.current;
    if (now?.turn === turn) show({ ...now, stream });
    else discard({ ...next, stream }, stream);
  }

  const change = (queue: PlayQueue) => {
    if (latest.current !== undefined) show({ ...latest.current, queue });
  };

  function move(by: number) {
    const now = latest.current;
    const queue = now === undefined ? undefined : PlayQueue.move(now.queue, by);
    if (now !== undefined && queue !== undefined) void start(now, queue);
  }

  function stop() {
    turns.current++;
    show(undefined);
  }

  // Another account, or none, does not go on with this one's music.
  const { token } = session;
  useEffect(() => stop, [token]);

  return {
    playing,
    added,

    /** Plays `song` and then what follows it in `list`, or in its album when it came alone. */
    play: async (
      song: MediaItem,
      list?: readonly MediaItem[],
      server: VerifiedServer = catalog.server,
    ) => {
      const from = { client, server };
      const started = start(from, PlayQueue.from(song, list));
      const { turn } = latest.current ?? {};
      if (list === undefined && song.parentRatingKey !== undefined) {
        // Without its album there is just nothing after this song.
        const album = await runResult(client.children(from.server, song.parentRatingKey));
        const now = latest.current;
        if (Result.isSuccess(album) && now !== undefined && now.turn === turn)
          change(PlayQueue.within(now.queue, album.success));
      }
      await started;
    },

    /** Whether this item is what plays. Another server can use the same number for something else. */
    isPlaying: (item: MediaItem) =>
      playing?.song.ratingKey === item.ratingKey &&
      playing.server.machineIdentifier === catalog.server.machineIdentifier,

    /** Adds a song, or all of an album's. */
    queue: async (item: MediaItem, end: QueueEnd, server: VerifiedServer = catalog.server) => {
      const songs = await runResult(
        item.type === "album" ? client.children(server, item.ratingKey) : Effect.succeed([item]),
      );
      if (Result.isFailure(songs))
        return notices.say(
          "Play",
          Problem.of(songs.failure, { before: `${item.title} is not in the queue.` }),
        );
      const found = songs.success.filter(Library.isPlayable);
      const now = latest.current;
      if (found.length === 0)
        return notices.say(
          "Play",
          Problem.say(`${item.title} has nothing to play, so the queue is as it was.`),
        );
      // What was playing may have ended meanwhile.
      if (now === undefined) return;
      notices.settle("Play");
      change(PlayQueue.add(now.queue, found, end));
      setAdded(
        end === "Next" ? `${item.title} plays next` : `${item.title} was added to the queue`,
      );
      window.clearTimeout(addedTimer.current);
      addedTimer.current = window.setTimeout(() => setAdded(undefined), addedShownMs);
    },

    skip: move,
    /** Starts the song `place` places into what comes next. */
    jump: (place: number) => move(place + 1),
    remove: (place: number) => {
      if (latest.current !== undefined) change(PlayQueue.remove(latest.current.queue, place));
    },
    /** Asks again for a song that did not open. The bar says why, should it fail again. */
    retry: async () => {
      const now = latest.current;
      if (now !== undefined) await start(now, now.queue);
      return undefined;
    },
    /** This song is about to end: gets the next one ready, so that there is no gap. */
    prepareNext: () => {
      const now = latest.current;
      const [song] = now === undefined ? [] : PlayQueue.upNext(now.queue);
      if (now === undefined || song === undefined || ahead.current?.song === song) return;
      const before = ahead.current;
      if (before !== undefined) void before.stream.then((stream) => discard(now, stream));
      ahead.current = { song, stream: open(now, song) };
    },
    stop,
  };
}

export type Music = ReturnType<typeof useMusic>;
