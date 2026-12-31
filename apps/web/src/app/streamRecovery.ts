/** Going on with a film, an episode or a song whose stream broke off. */
import { useEffect, useMemo, useRef, useSyncExternalStore } from "react";
import type { Problem } from "../client/problem";
import type { Interruption, StreamLoss } from "../components/ui/streamLoss";
import { ReachWords } from "./Reach";
import { type Clock, systemClock } from "./reconnect";
import type { Reachability } from "./serverWatch";

/** A stream dropped again within this long of being opened again is not coming back. */
const intervalMs = 30_000;
/** A server that was away needs a few openings until it can make a stream again. */
const openingsAfterOutage = 4;
/** Each of them waits this much longer than the one before. */
const pauseMs = 3_000;
/** What is loaded is played until this little is left, and only then given up for a new stream. */
const nearlyDrySeconds = 1;
const lookMs = 500;
/** Nobody may be there any more after this long, and a film would start in an empty room. */
const patienceMs = 10 * 60_000;
/** How long a press of Try Again shows that something is done about it. */
const askedMs = 1_500;

/** What there is to say of a stream once the picture stands still. */
type StreamState =
  | { readonly kind: "Flowing" }
  /** The server is gone. The stream goes on by itself when it is back. */
  | { readonly kind: "Away" }
  /** The server is there, and is to send a new stream. */
  | { readonly kind: "Opening"; readonly afterOutage: boolean }
  | { readonly kind: "GaveUp"; readonly problem: Problem };

type Phase =
  | { readonly kind: "Flowing" }
  /** The server is asked whether it is there. Until then nothing has changed for the viewer. */
  | { readonly kind: "Asking"; readonly before: "Flowing" | "Attached" }
  | { readonly kind: "Away" }
  /** An opening waits for its turn. */
  | { readonly kind: "Due" }
  | { readonly kind: "Planning" }
  /** The new stream is in the player, and has not sent anything yet. */
  | { readonly kind: "Attached" }
  | { readonly kind: "GaveUp"; readonly problem: Problem };

const nothing = () => {};
const flowing = { kind: "Flowing" } as const;

const shown = (phase: Phase, afterOutage: boolean): StreamState => {
  switch (phase.kind) {
    case "Asking":
      return phase.before === "Attached" ? { kind: "Opening", afterOutage } : flowing;
    case "Due":
    case "Planning":
    case "Attached":
      return { kind: "Opening", afterOutage };
    default:
      return phase;
  }
};

/** Whether a stream that broke off is opened again: not when that has just been done. */
export const Reopening = {
  make: (now: () => number = () => performance.now()) => {
    let reopenedAt: number | undefined;
    const isAllowed = () => reopenedAt === undefined || now() - reopenedAt >= intervalMs;
    return {
      isAllowed,
      /** Answers whether it is, and counts as done then. */
      take: () => {
        const allowed = isAllowed();
        if (allowed) reopenedAt = now();
        return allowed;
      },
    };
  },
} as const;

export type StreamRecovery = ReturnType<typeof StreamRecovery.make>;

export const StreamRecovery = {
  /**
   * Decides what becomes of a stream that broke off. PMS ends a transcode that sat paused for a few
   * minutes, and one that restarted has forgotten them all: both answer its pieces with 404. The
   * first is opened again once. After an outage the new stream answers 404 as well for some seconds,
   * so it gets several openings.
   */
  make: (options: {
    readonly server: Pick<Reachability, "standing" | "subscribe" | "settled" | "wait" | "hurry">;
    /** Has the server make the stream anew, from where the viewer is. Resolves to why it did not. */
    readonly reopen: () => Promise<Problem | undefined>;
    /** How much is loaded after the place that plays. */
    readonly leftSeconds: () => number;
    /** The first of the stream is there after an outage, and about to play. */
    readonly onReturn?: (() => void) | undefined;
    readonly clock?: Clock;
  }) => {
    const { server, clock = systemClock } = options;
    let phase: Phase = flowing;
    let state: StreamState = flowing;
    let loss: StreamLoss | undefined;
    /** Whether the server was away lately. */
    let wasAway = false;
    /** How often the stream was opened since. */
    let openings = 0;
    const ordinary = Reopening.make(clock.now);
    let hasCarriedOn = false;
    /** Whether nothing has come since the server was away. */
    let isReturning = false;
    /** Whether the stream in the player is known to be no more. */
    let isForgotten = false;
    let stoodAt: number | undefined;
    /** Another number whenever something else is under way, so that a late answer changes nothing. */
    let turn = 0;
    let stopWaiting: () => void = nothing;
    let stopHearing: () => void = nothing;
    let cancelNext: () => void = nothing;
    let cancelPatience: () => void = nothing;
    let cancelSettled: () => void = nothing;
    const listeners = new Set<() => void>();

    function set(to: Phase) {
      phase = to;
      const now = shown(to, wasAway);
      if (now.kind === state.kind && now.kind !== "GaveUp") return;
      state = now;
      for (const listener of listeners) listener();
    }

    /** Ends whatever was under way. */
    function begin(): number {
      cancelNext();
      stopHearing();
      stopWaiting();
      cancelNext = stopHearing = stopWaiting = nothing;
      return ++turn;
    }

    function giveUp(problem: Problem) {
      begin();
      set({ kind: "GaveUp", problem });
    }

    /** The outage is over once the stream has flowed for a while. */
    function settleSoon() {
      cancelSettled();
      cancelSettled = clock.after(intervalMs, () => {
        wasAway = false;
        openings = 0;
        hasCarriedOn = false;
      });
    }

    async function ask(about: StreamLoss) {
      const before = phase.kind === "Attached" ? "Attached" : "Flowing";
      const mine = begin();
      loss = about;
      set({ kind: "Asking", before });
      // Has the server looked at, now and every few seconds until this is over.
      stopWaiting = server.wait();
      const standing = await server.settled();
      if (mine !== turn) return;
      if (standing === "Gone") away();
      else isThere(before);
    }

    function away() {
      wasAway = true;
      openings = 0;
      loss?.rest?.();
      set({ kind: "Away" });
      stopHearing = server.subscribe(() => {
        if (server.standing() === "Answers") isBack();
      });
      watchPatience();
    }

    function watchPatience() {
      cancelPatience();
      if (phase.kind !== "Away" || stoodAt === undefined) return;
      cancelPatience = clock.after(stoodAt + patienceMs - clock.now(), () => {
        if (phase.kind === "Away" && loss !== undefined) giveUp(loss.problem);
      });
    }

    function isBack() {
      begin();
      isReturning = true;
      cancelPatience();
      if (loss?.carryOn === undefined || isForgotten) return next();
      carryOn(loss.carryOn);
    }

    /** The same stream, which the server may still have. If not, its next piece says so. */
    function carryOn(go: () => void) {
      hasCarriedOn = true;
      set(flowing);
      settleSoon();
      go();
    }

    /** The server answers, so it is this stream that something is wrong with. */
    function isThere(before: "Flowing" | "Attached") {
      begin();
      if (loss === undefined || !loss.isFatal) {
        if (before === "Flowing") settleSoon();
        return set({ kind: before });
      }
      if (loss.carryOn !== undefined && !hasCarriedOn && !isForgotten) return carryOn(loss.carryOn);
      if (wasAway || ordinary.isAllowed()) loss.rest?.();
      next();
    }

    /** Opens the stream when it is its turn, or gives up. */
    function next() {
      if (loss === undefined) return;
      if (wasAway ? openings >= openingsAfterOutage : !ordinary.take()) return giveUp(loss.problem);
      begin();
      set({ kind: "Due" });
      if (!wasAway) return void open();
      const isFirst = openings === 0;
      const look = () => {
        if (isFirst && options.leftSeconds() > nearlyDrySeconds)
          cancelNext = clock.after(lookMs, look);
        else void open();
      };
      if (isFirst) look();
      else cancelNext = clock.after(pauseMs * openings, look);
    }

    async function open() {
      const mine = begin();
      openings += 1;
      isForgotten = true;
      set({ kind: "Planning" });
      const problem = await options.reopen();
      if (mine !== turn) return;
      if (problem !== undefined) {
        if (loss !== undefined) void ask({ ...loss, isFatal: true, problem });
        return;
      }
      isForgotten = false;
      set({ kind: "Attached" });
    }

    return {
      state: () => state,
      subscribe: (listener: () => void) => {
        listeners.add(listener);
        return () => void listeners.delete(listener);
      },

      /** The stream broke off. Answers whether something is done about it. */
      lost: (now: StreamLoss): boolean => {
        switch (phase.kind) {
          case "Asking":
          case "Away":
            // The same news, but it can be worse by now.
            if (now.isFatal || loss === undefined) loss = now;
            if (now.kind === "Dropped") isForgotten = true;
            return true;
          case "Due":
          case "Planning":
          case "GaveUp":
            return true;
          default:
        }
        const isOrdinary = !wasAway;
        const isOver = now.kind === "Dropped" || now.kind === "CutShort";
        if (isOver && isOrdinary && !ordinary.isAllowed()) {
          set(flowing);
          return false;
        }
        cancelSettled();
        if (now.kind !== "Dropped") {
          void ask(now);
          return true;
        }
        loss = now;
        isForgotten = true;
        now.rest?.();
        next();
        return true;
      },

      /** The server has sent something that plays. */
      flows: () => {
        if (isReturning && (phase.kind === "Flowing" || phase.kind === "Attached")) {
          isReturning = false;
          options.onReturn?.();
        }
        if (phase.kind === "Flowing" && !wasAway) hasCarriedOn = false;
        if (phase.kind !== "Attached") return;
        set(flowing);
        settleSoon();
      },

      /** Whether the picture stands still. */
      stands: (stands: boolean) => {
        if (!stands) stoodAt = undefined;
        else stoodAt ??= clock.now();
        watchPatience();
      },

      /** The viewer does not want to wait. */
      again: async () => {
        if (phase.kind === "GaveUp") {
          wasAway = true;
          openings = 0;
          if (stoodAt !== undefined) stoodAt = clock.now();
          return open();
        }
        if (phase.kind === "Due") return open();
        server.hurry();
        return new Promise<void>((done) => void clock.after(askedMs, done));
      },

      stop: () => {
        begin();
        cancelPatience();
        cancelSettled();
        phase = flowing;
        state = flowing;
      },
    };
  },
} as const;

/** Recovery of the stream in one player, and what there is to say of it. */
export function useStreamRecovery(options: {
  readonly reach: Reachability;
  readonly server: string;
  /** Whether the room says where it goes on. */
  readonly isInRoom: boolean;
  readonly reopen: () => Promise<Problem | undefined>;
  readonly leftSeconds: () => number;
  readonly onReturn: (() => void) | undefined;
}) {
  const { reach } = options;
  const latest = useRef(options);
  latest.current = options;
  const recovery = useMemo(
    () =>
      StreamRecovery.make({
        server: reach,
        reopen: () => latest.current.reopen(),
        leftSeconds: () => latest.current.leftSeconds(),
        onReturn: () => latest.current.onReturn?.(),
      }),
    [reach],
  );
  useEffect(() => recovery.stop, [recovery]);
  const state = useSyncExternalStore(recovery.subscribe, recovery.state, recovery.state);
  const reaching = useSyncExternalStore(reach.subscribe, reach.reaching, reach.reaching);
  const place = options.isInRoom ? "where the room is" : "from the same place";
  const interruption = ((): Interruption | undefined => {
    switch (state.kind) {
      case "Flowing":
        return undefined;
      case "GaveUp":
        return state;
      case "Away": {
        const { server } = options;
        const why =
          reaching === undefined
            ? `Cannot reach ${server}.`
            : `${ReachWords.title(reaching, { server })}. ${ReachWords.reason(reaching)}`;
        const text = `${why} Playback goes on by itself ${place} once it is back.`;
        return { kind: "Waiting", problem: { text } };
      }
      case "Opening":
        // After a long pause it is opened again too, which takes a moment and needs no words.
        return state.afterOutage
          ? {
              kind: "Waiting",
              problem: {
                text: `${options.server} is back. Playback goes on ${place} as soon as it sends more.`,
              },
            }
          : undefined;
    }
  })();
  return { recovery, interruption };
}
