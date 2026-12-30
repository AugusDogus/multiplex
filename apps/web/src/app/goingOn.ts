/** Up Next, alone and in a room, where everybody goes on together. */
import { Result } from "effect";
import { useCallback, useEffect, useRef, useState } from "react";
import type { Session } from "../client/auth";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { NextRoom, nextRoomTimes } from "../client/nextRoom";
import type { Quality } from "../client/playback";
import { Problem } from "../client/problem";
import { Markers, resolveUpNext } from "../client/streams";
import { Arbiter, type ArbiterState } from "../client/syncplay/arbiter";
import type { SyncPlaySession } from "../client/syncplay/session";
import { Succession } from "../client/syncplay/succession";
import type { Room } from "../client/together";
import { UpNext, type UpNextPrompt } from "../components/ui";
import { runCancellable, runResult } from "./run";
import { Storage } from "./storage";
import type { Notices } from "./useNotice";

/** What follows `episode`: the next in the season, else the first of the next season. */
export function useNextEpisode(
  client: WebClient,
  server: VerifiedServer,
  episode: MediaItem | undefined,
  say: Notices["say"],
) {
  const [next, setNext] = useState<MediaItem>();
  useEffect(() => {
    if (episode === undefined) return;
    let cancelled = false;
    void runResult(resolveUpNext(episode, (key) => client.children(server, key))).then((result) => {
      if (cancelled) return;
      if (Result.isSuccess(result)) setNext(result.success);
      else say("UpNext", Problem.of(result.failure, { before: "The next episode was not found." }));
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, episode, say]);
  return next;
}

/** The Auto Play switch, which this browser remembers. */
export function useAutoPlay() {
  const [on, setOn] = useState(Storage.autoPlay);
  const toggle = {
    label: "Auto Play",
    on,
    onChange: (to: boolean) => {
      Storage.saveAutoPlay(to);
      setOn(to);
    },
  };
  return { on, toggle };
}

/** The card that offers `next` while `item` plays. */
export function upNextPrompt(
  next: MediaItem,
  item: MediaItem,
  autoPlay: boolean,
  onPlay: UpNextPrompt["onPlay"],
): UpNextPrompt {
  const code = Library.episodeCode(next);
  const credits = Markers.of(item).find((m) => m.kind === "credits");
  return {
    title: code ? `${code} · ${next.title}` : next.title,
    ...(next.grandparentTitle ? { detail: next.grandparentTitle } : {}),
    ...(credits ? { fromMs: credits.startMs } : {}),
    ...(autoPlay ? { autoplaySeconds: UpNext.autoplaySeconds } : {}),
    onPlay,
  };
}

/** How a seat came here from the room of the episode before. */
export type Follows = {
  /** The seats that were there too, and go on by themselves. */
  readonly awaited: readonly string[];
  /** Who was invited there, and could not be here. */
  readonly leftOut: readonly string[];
  /** What the viewer picked in the player, if they did. */
  readonly quality?: Quality;
};

/** Finds or makes the room for `next`. Resolves to what enters it, or to why there is none. */
export type OpenNext = (
  next: MediaItem,
  why: "Asked" | "Due",
  signal: AbortSignal,
) => Promise<Result.Result<(quality: Quality | undefined) => void, Problem> | undefined>;

/** How long after coming from the episode before the others may still be on their way. */
const arrivalMs = 15_000;

/**
 * Whether the people of a room are going on now, so that nobody is told who comes and goes: from
 * when the next episode is offered, and until all have had time to come.
 */
export const isGoingOn = (
  state: ArbiterState,
  upNext: UpNextPrompt | undefined,
  durationMs: number | undefined,
  /** When this seat came here from the episode before, if it did. */
  cameAtMs: number | undefined,
  nowMs: number,
): boolean =>
  (cameAtMs !== undefined && nowMs - cameAtMs < arrivalMs) ||
  (upNext !== undefined &&
    durationMs !== undefined &&
    UpNext.visible(upNext, Arbiter.positionAt(state, nowMs) / 1_000, durationMs / 1_000));

/** How long after its end a room takes along a player that never got there. */
const stuckMs = 3_000;

/** Takes this seat, with the others, to the room of the next episode. */
export function useGoingOn(options: {
  readonly client: WebClient;
  readonly session: Session;
  readonly server: VerifiedServer;
  readonly room: Room;
  readonly sync: SyncPlaySession;
  readonly next: MediaItem | undefined;
  readonly durationMs: number | undefined;
  readonly autoPlay: boolean;
  /** Whether the player shows. In the lobby nobody is taken along; there it is offered. */
  readonly isShown: boolean;
  /** How many sit in the room. One less can mean that they go on. */
  readonly seated: number;
  readonly notices: Notices;
  readonly open: OpenNext;
  readonly enter: (go: (quality: Quality | undefined) => void) => void;
}) {
  const { client, session, server, room, sync, next, durationMs, autoPlay, isShown, seated } =
    options;
  const [isOpening, setIsOpening] = useState(false);
  const [isOffered, setIsOffered] = useState(false);
  const [isOver, setIsOver] = useState(false);
  const [haveGoneOn, setHaveGoneOn] = useState(false);
  /** What is under way, until the player closes or the page goes. */
  const going = useRef<AbortController>(null);
  const cancel = useCallback(() => {
    going.current?.abort();
    going.current = null;
    setIsOpening(false);
  }, []);
  useEffect(() => cancel, [cancel]);

  async function goOn(why: "Asked" | "Due") {
    if (next === undefined || going.current !== null) return;
    const abort = new AbortController();
    going.current = abort;
    setIsOpening(true);
    options.notices.settle("Room");
    const opened = await options.open(next, why, abort.signal);
    if (opened === undefined) return;
    if (Result.isSuccess(opened)) return options.enter(opened.success);
    going.current = null;
    setIsOpening(false);
    options.notices.say("Room", opened.failure);
  }
  const latest = useRef(goOn);
  latest.current = goOn;

  // The room's clock runs on while a player waits for data.
  const isTimed = isShown && next !== undefined && autoPlay && durationMs !== undefined;
  useEffect(() => {
    if (!isTimed) return;
    const timer = setInterval(() => {
      const state = sync.state();
      setIsOver(
        sync.hasAuthoritativeState() &&
          !state.paused &&
          Arbiter.positionAt(state, Date.now()) > durationMs + stuckMs,
      );
    }, 1_000);
    return () => {
      clearInterval(timer);
      setIsOver(false);
    };
  }, [isTimed, sync, durationMs]);

  // Somebody can go on while the credits roll. Whoever is offered the same goes with them.
  const isWatching = isShown && isOffered && autoPlay && !isOpening;
  useEffect(() => {
    if (next === undefined || !isWatching) return;
    const abort = new AbortController();
    const timer = setInterval(() => {
      if (Succession.others(sync.seats().keys(), sync.username()).length === 0) return;
      // A look that fails is made up for by the next, and by the end of the episode.
      const look = NextRoom.look(client, session, { room, sync, server }, next);
      void runCancellable(look, abort.signal).then((found) => {
        if (found !== undefined && Result.isSuccess(found) && found.success)
          void latest.current("Due");
      });
    }, nextRoomTimes.lookMs);
    return () => {
      clearInterval(timer);
      abort.abort();
    };
  }, [isWatching, client, session, server, room, sync, next]);

  // Whoever goes on leaves this room once the next one is there.
  useEffect(() => {
    if (next === undefined || isShown) return;
    const abort = new AbortController();
    const look = NextRoom.look(client, session, { room, sync, server }, next);
    void runCancellable(look, abort.signal).then((found) => {
      if (found !== undefined && Result.isSuccess(found)) setHaveGoneOn(!!found.success);
    });
    return () => abort.abort();
  }, [isShown, seated, client, session, server, room, sync, next]);

  return {
    goOn,
    /** The player closed: whoever closes it is not to be taken along any more. */
    cancel,
    isOpening,
    /** The others went on, and this viewer sits in the lobby they left. */
    haveGoneOn: haveGoneOn && !isShown,
    card: { isOver, isOpening, onOffered: setIsOffered },
  };
}
