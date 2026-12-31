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
/** The same for one made anew behind what is loaded. After that it only plays to its end. */
const renewalsAtMost = 4;
/** Each of them waits this much longer than the one before. */
const pauseMs = 3_000;
/** One made anew behind what is loaded has this long to send something. */
const renewalMs = 10_000;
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

/** What was under way when something did not come. */
type Before = "Flowing" | "Renewing" | "Attached";

type Phase =
  | { readonly kind: "Flowing" }
  /** The server is asked whether it is there. Until then nothing has changed for the viewer. */
  | { readonly kind: "Asking"; readonly before: Before }
  | { readonly kind: "Away" }
  /** An opening waits for its turn. */
  | { readonly kind: "Due" }
  /** The stream is made anew behind what is loaded, which plays on meanwhile. */
  | { readonly kind: "Renewing" }
  | { readonly kind: "Planning" }
  /** The new stream is in the player, and has not sent anything yet. */
  | { readonly kind: "Attached" }
  | { readonly kind: "GaveUp"; readonly problem: Problem };

const nothing = () => {};
const flowing = { kind: "Flowing" } as const;

const shown = (phase: Phase, afterOutage: boolean): StreamState => {
  switch (phase.kind) {
    case "Asking":
      return phase.before === "Flowing" ? flowing : { kind: "Opening", afterOutage };
    case "Due":
    case "Renewing":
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
   * minutes, and one that restarted has forgotten them all: both answer its pieces with 404. While
   * enough is loaded, the stream is made anew behind that, and nobody notices. Otherwise another is
   * opened in its place, once. After an outage the new one answers 404 as well for some seconds, so
   * it gets several openings.
   */
  make: (options: {
    readonly server: Pick<Reachability, "standing" | "subscribe" | "settled" | "wait" | "hurry">;
    /** Has the server make the stream anew, from where the viewer is. Resolves to why it did not. */
    readonly reopen: () => Promise<Problem | undefined>;
    /** How much is loaded after the place that plays. */
    readonly leftSeconds: () => number;
    /** The picture runs again after an outage. */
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
    /** How often it was made anew behind what is loaded. */
    let renewals = 0;
    const ordinary = Reopening.make(clock.now);
    let hasCarriedOn = false;
    /** Whether nothing has come since the server was away. */
    let isReturning = false;
    /** Whether the server is back and the picture, which had stopped, does not run yet. */
    let isStill = false;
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
    const isPlaying = () => options.leftSeconds() > nearlyDrySeconds;
    /** Whether what comes now is of the stream that is to go on. */
    const isSending = () =>
      phase.kind === "Flowing" || phase.kind === "Renewing" || phase.kind === "Attached";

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
        renewals = 0;
        hasCarriedOn = false;
      });
    }

    async function ask(about: StreamLoss) {
      const before =
        phase.kind === "Attached" || phase.kind === "Renewing" ? phase.kind : "Flowing";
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
      renewals = 0;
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
      isStill = !isPlaying();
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
    function isThere(before: Before) {
      begin();
      if (loss === undefined) return set({ kind: before });
      // Asked for the first time since an outage, a stream that is still there would have come.
      const isLostSince = isReturning && before === "Flowing" && loss.kind !== "Stuck";
      const isRefused = loss.kind === "Refused" && (wasAway || ordinary.isAllowed());
      if (isLostSince || isRefused || before === "Renewing") isForgotten = true;
      else if (!loss.isFatal) {
        if (before === "Flowing") settleSoon();
        return set({ kind: before });
      }
      if (loss.carryOn !== undefined && !hasCarriedOn && !isForgotten) return carryOn(loss.carryOn);
      if (wasAway || ordinary.isAllowed()) loss.rest?.();
      next();
    }

    /** Has the stream made anew or opens another when it is the turn of that, or gives up. */
    function next() {
      if (loss === undefined) return;
      const { renew } = loss;
      const isAllowed = wasAway ? openings < openingsAfterOutage : renewals > 0 || ordinary.take();
      if (!isAllowed) return giveUp(loss.problem);
      begin();
      set({ kind: "Due" });
      if (!isPlaying() || (renew === undefined && openings > 0)) {
        if (openings === 0 || !wasAway) return void open();
        cancelNext = clock.after(pauseMs * openings, () => void open());
        return;
      }
      if (renew === undefined && !wasAway) return void open();
      const dueAt = clock.now() + pauseMs * renewals;
      const look = () => {
        if (!isPlaying()) void open();
        else if (renew !== undefined && renewals < renewalsAtMost && clock.now() >= dueAt)
          makeAnew(renew);
        else cancelNext = clock.after(lookMs, look);
      };
      look();
    }

    function makeAnew(renew: () => void) {
      begin();
      renewals += 1;
      isForgotten = true;
      set({ kind: "Renewing" });
      cancelNext = clock.after(renewalMs, () => {
        loss?.rest?.();
        next();
      });
      renew();
    }

    async function open() {
      const mine = begin();
      openings += 1;
      renewals = 0;
      isForgotten = true;
      isStill = wasAway;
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
            if (now.isFatal || loss === undefined || loss.kind === "Stuck") loss = now;
            if (now.kind === "Dropped") isForgotten = true;
            return true;
          case "Due":
          case "Planning":
          case "GaveUp":
            return true;
          default:
        }
        // Whatever is loaded still plays, and once that is over another stream is opened.
        if (phase.kind === "Renewing" && now.kind === "Stuck") return true;
        const isOrdinary = !wasAway && phase.kind !== "Renewing";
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
        const { kind } = phase;
        if (isSending()) isReturning = false;
        if (kind === "Flowing" && !wasAway) hasCarriedOn = false;
        if (kind !== "Attached" && kind !== "Renewing") return;
        begin();
        isForgotten = false;
        set(flowing);
        settleSoon();
      },

      /** What was sent can be played now. */
      runs: () => {
        if (!isStill || !isSending()) return;
        isStill = false;
        options.onReturn?.();
      },
      isStill: () => isStill,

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
