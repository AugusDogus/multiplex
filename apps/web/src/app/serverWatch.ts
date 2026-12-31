/** Notices that the server of a page has gone, and that it is back. One that answers is not asked. */
import { Result } from "effect";
import { HttpStatusError, NetworkError } from "../client/errors";
import type { Unreached } from "./openAccount";
import {
  type Clock,
  type Outcome,
  type Reaching,
  reconnect,
  type Reconnect,
  systemClock,
} from "./reconnect";

/**
 * Whether a request failed because the server is not there, or not yet: one that restarts answers
 * 503 for a while. A refusal, or something that it does not have, says nothing of the kind.
 */
export const isUnanswered = (error: unknown): boolean =>
  error instanceof NetworkError || (error instanceof HttpStatusError && error.status >= 500);

/** How a server stands with whoever looks at a page of it. */
type Standing =
  | { readonly kind: "Answers" }
  /** A read has failed or takes long. It is being asked whether that was only that one. */
  | { readonly kind: "Doubted" }
  | { readonly kind: "Gone"; readonly reaching: Reaching<Unreached> };

/** What a page misses while its server is gone: nothing that it has to show, or some part of it. */
export type Lack = "All" | "Part";

type Read = Promise<Result.Result<unknown, { readonly message: string }>>;

/** What the pages of one server need to know of that, and what they say of it. */
export type Reachability = {
  readonly standing: () => Standing["kind"];
  readonly subscribe: (listener: () => void) => () => void;
  /** Hears how a read goes, which is how anybody notices. */
  readonly follow: (answer: Read) => void;
  /** Whether it is there, as soon as that is known. */
  readonly settled: () => Promise<"Answers" | "Gone">;
  /** Something on screen is missing until the server is back. The answer takes that back. */
  readonly lack: (what: Lack) => () => void;
  /**
   * Something cannot go on without the server, such as a film: it is looked for now, and every few
   * seconds while it is gone. The answer ends that.
   */
  readonly wait: () => () => void;
  /** The viewer does not want to wait for the next look. */
  readonly hurry: () => void;
  /** Why it is gone, as far as is known. */
  readonly reaching: () => Reaching<Unreached> | undefined;
};

const nothing = () => {};
const noTries = () => undefined;

/** For pages without a server that could go, such as those of a test. */
export const alwaysThere: Reachability = {
  standing: () => "Answers",
  subscribe: () => nothing,
  follow: nothing,
  settled: () => Promise.resolve("Answers"),
  lack: () => nothing,
  wait: () => nothing,
  hurry: nothing,
  reaching: () => undefined,
};

/** Whether something failed because the server is gone, once that is known. */
export const isGone = async (reach: Reachability, failure: unknown) =>
  isUnanswered(failure) && (await reach.settled()) === "Gone";

/** A read that takes this long has the server looked at, long before it gives up. */
const slowMs = 5_000;
/** How often a server is looked for that somebody waits for, in between the tries. */
const waitMs = 3_000;
/** One thing that fails over and over is read again by itself this often at most. */
const againMs = 60_000;

const answering: Standing = { kind: "Answers" };
const doubted: Standing = { kind: "Doubted" };

/** The tries to get back to a server: its own, or those that the app starts with. */
type Tries = () => Reconnect | undefined;
type Entry = {
  standing: Standing;
  /** Whether a page has failed to get something meanwhile. */
  missed: boolean;
  tries: Tries;
};

export function makeServerWatch<Back>(ask: {
  /** Whether anybody would see that it is gone. */
  readonly isWatched: (machineIdentifier: string) => boolean;
  /** One light request. */
  readonly answers: (machineIdentifier: string) => Promise<boolean>;
  readonly reopen: (
    machineIdentifier: string,
    tries: number,
    signal: AbortSignal,
  ) => Promise<Outcome<Back, Unreached>>;
  readonly onOpened: (machineIdentifier: string, value: Back) => void;
  readonly onRejected: () => void;
  readonly clock?: Clock;
}) {
  const clock = ask.clock ?? systemClock;
  /** The servers there is something to say of. Every other one answers, as far as is known. */
  const entries = new Map<string, Entry>();
  const listeners = new Set<() => void>();
  const backListeners = new Set<(machineIdentifier: string) => void>();
  const readAgainAt = new Map<string, number>();
  /** How many things on screen are missing, by server. */
  const lacking = new Map<string, Readonly<Record<Lack, number>>>();
  /** How many players wait for a server, by the server. */
  const waiting = new Map<string, number>();
  const isWatched = (id: string) => waiting.has(id) || ask.isWatched(id);

  const changed = () => {
    for (const listener of listeners) listener();
  };
  const isBack = (id: string) => {
    for (const listener of backListeners) listener(id);
  };
  const standing = (id: string) => entries.get(id)?.standing ?? answering;
  const subscribe = (listener: () => void) => {
    listeners.add(listener);
    return () => void listeners.delete(listener);
  };

  function leave(id: string) {
    const entry = entries.get(id);
    if (entry === undefined) return;
    entries.delete(id);
    entry.tries()?.stop();
    changed();
  }

  /** `missed` is whether something failed, rather than that it takes long. */
  async function doubt(id: string, missed: boolean) {
    const known = entries.get(id);
    if (known !== undefined) {
      known.missed ||= missed;
      return;
    }
    if (!isWatched(id)) return;
    const entry: Entry = { standing: doubted, missed, tries: noTries };
    entries.set(id, entry);
    changed();
    const answers = await ask.answers(id);
    if (entries.get(id) !== entry) return;
    if (answers) {
      entries.delete(id);
      const now = clock.now();
      const isDue = entry.missed && now - (readAgainAt.get(id) ?? -Infinity) > againMs;
      if (isDue) {
        readAgainAt.set(id, now);
        isBack(id);
      }
      return changed();
    }
    const link = reconnect<Back, Unreached>({
      attempt: (tries, signal) => ask.reopen(id, tries, signal),
      onChange: (reaching) => show(id, reaching),
      onOpened: (value) => {
        entries.delete(id);
        ask.onOpened(id, value);
        isBack(id);
        changed();
      },
      onRejected: ask.onRejected,
      clock,
    });
    entry.tries = () => link;
  }

  /** How the tries go. There is nothing to say until one has failed, or takes long. */
  function show(id: string, reaching: Reaching<Unreached>) {
    const entry = entries.get(id);
    if (entry === undefined || (reaching.failure === undefined && !reaching.slow)) return;
    entry.standing = { kind: "Gone", reaching };
    changed();
  }

  function follow(id: string, answer: Read) {
    const enough = clock.after(slowMs, () => void doubt(id, false));
    void answer.then((result) => {
      enough();
      if (Result.isFailure(result))
        return isUnanswered(result.failure) ? doubt(id, true) : undefined;
      const now = standing(id);
      // While it is plex.tv that does not answer, the server's own answers are no news.
      const why = now.kind === "Gone" ? now.reaching.failure?.why : undefined;
      if (why === "Server" || why === "ServerError") entries.get(id)?.tries()?.again();
    });
  }

  const settled = (id: string) =>
    new Promise<"Answers" | "Gone">((resolve) => {
      const look = () => {
        const { kind } = standing(id);
        if (kind !== "Doubted") resolve(kind);
        return kind !== "Doubted";
      };
      if (look()) return;
      const stop = subscribe(() => {
        if (look()) stop();
      });
    });

  function lack(id: string, what: Lack) {
    const count = (by: number) => {
      const counts = lacking.get(id) ?? { All: 0, Part: 0 };
      lacking.set(id, { ...counts, [what]: counts[what] + by });
      changed();
    };
    count(1);
    return () => count(-1);
  }

  function wait(id: string) {
    let isOver = false;
    let cancel = nothing;
    waiting.set(id, (waiting.get(id) ?? 0) + 1);
    /** One light request. The tries, which cost more, follow only when it is answered. */
    async function look() {
      const { kind } = standing(id);
      if (kind === "Gone" && (await ask.answers(id)))
        entries.get(id)?.tries()?.again({ restart: true });
      if (!isOver) cancel = clock.after(waitMs, () => void look());
    }
    void doubt(id, false);
    cancel = clock.after(waitMs, () => void look());
    return () => {
      if (isOver) return;
      isOver = true;
      cancel();
      const others = (waiting.get(id) ?? 1) - 1;
      if (others > 0) waiting.set(id, others);
      else waiting.delete(id);
    };
  }

  const reachabilities = new Map<string, Reachability>();

  return {
    /** For the pages of one server; the same one each time. */
    of: (id: string): Reachability => {
      const known = reachabilities.get(id);
      if (known !== undefined) return known;
      const made: Reachability = {
        standing: () => standing(id).kind,
        subscribe,
        follow: (answer) => follow(id, answer),
        settled: () => settled(id),
        lack: (what) => lack(id, what),
        wait: () => wait(id),
        hurry: () => entries.get(id)?.tries()?.again(),
        reaching: () => {
          const now = standing(id);
          return now.kind === "Gone" ? now.reaching : undefined;
        },
      };
      reachabilities.set(id, made);
      return made;
    },
    standing,
    subscribe,
    follow,
    settled,
    /** Hears of each server that answers again, once what is known of it is up to date. */
    onBack: (listener: (machineIdentifier: string) => void) => {
      backListeners.add(listener);
      return () => void backListeners.delete(listener);
    },
    doubt: (id: string) => void doubt(id, true),

    lacks: (id: string): Lack | undefined => {
      const counts = lacking.get(id);
      if (counts === undefined) return undefined;
      return counts.All > 0 ? "All" : counts.Part > 0 ? "Part" : undefined;
    },

    /** The app opens on what was here last time, and tries to reach the server by itself. */
    starting: (id: string, tries: Tries) => {
      entries.set(id, { standing: doubted, missed: false, tries });
      changed();
    },
    show,
    /** It has reached it. */
    started: (id: string) => {
      const entry = entries.get(id);
      if (entry === undefined) return;
      entries.delete(id);
      if (entry.missed || entry.standing.kind === "Gone") isBack(id);
      changed();
    },

    /** The viewer, or the network, says that now is a good time. */
    again: (options?: Parameters<Reconnect["again"]>[0]) => {
      for (const entry of entries.values()) entry.tries()?.again(options);
    },
    /** The tries to get back to a server, if it is gone. */
    triesFor: (id: string) => entries.get(id)?.tries(),
    /** Lets go of the servers that no page is on any more. */
    leaveUnwatched: () => {
      const unwatched = [...entries.keys()].filter((id) => !isWatched(id));
      for (const id of unwatched) leave(id);
    },
    stop: () => {
      const all = [...entries.keys()];
      for (const id of all) leave(id);
    },
  };
}
