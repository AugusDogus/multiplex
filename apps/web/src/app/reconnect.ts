/** What one try to open the account came to. */
export type Outcome<A, F> =
  | { readonly kind: "Opened"; readonly value: A }
  /** The sign-in itself was refused. Nothing else ends the trying. */
  | { readonly kind: "Rejected"; readonly message: string }
  | { readonly kind: "Failed"; readonly failure: F };

export type Reaching<F> = {
  /** Why the last try failed; absent until one has. */
  readonly failure?: F | undefined;
  /** Whether the first try has taken long enough to say so. */
  readonly slow: boolean;
  readonly next: { readonly kind: "Trying" } | { readonly kind: "Waiting"; readonly atMs: number };
};

export type Clock = {
  readonly now: () => number;
  /** Runs `fn` after `ms`; the answer cancels it. */
  readonly after: (ms: number, fn: () => void) => () => void;
};

const systemClock: Clock = {
  now: () => Date.now(),
  after: (ms, fn) => {
    const timer = setTimeout(fn, ms);
    return () => clearTimeout(timer);
  },
};

/** How long the first try may take before the viewer is told. */
const patienceMs = 6_000;

export const Reaching = {
  first: { slow: false, next: { kind: "Trying" } } as const satisfies Reaching<never>,
  /** 3 s after the first try, then twice as long each time, up to a minute. */
  delayMs: (tries: number) => Math.min(3_000 * 2 ** Math.min(tries, 10), 60_000),
  /** How long a server may take to say who it is: longer each time, for one that is only slow. */
  identityTimeoutMs: (tries: number) => Math.min(2_500 * 2 ** Math.min(tries, 10), 20_000),
} as const;

export type Reconnect = {
  /** Tries now. `restart` also gives up on a try under way, such as one from before the network was back. */
  readonly again: (options?: { readonly restart?: boolean }) => void;
  /**
   * While held no new try starts, and a server that answers waits: nothing may move away under a
   * viewer who is choosing something else.
   */
  readonly hold: (on: boolean) => void;
  readonly stop: () => void;
};

/** Tries until the account opens or the sign-in is refused, further apart each time. */
export function reconnect<A, F>(options: {
  /** `tries` is how many failed before this one. An aborted try may answer anything. */
  readonly attempt: (tries: number, signal: AbortSignal) => Promise<Outcome<A, F>>;
  readonly onChange: (state: Reaching<F>) => void;
  readonly onOpened: (value: A) => void;
  readonly onRejected: (message: string) => void;
  readonly clock?: Clock;
}): Reconnect {
  const clock = options.clock ?? systemClock;
  let state: Reaching<F> = Reaching.first;
  let tries = 0;
  let held = false;
  /** What waits for the hold to end. */
  let pending: (() => void) | undefined;
  let running: AbortController | undefined;
  let cancelWait: (() => void) | undefined;
  const cancelPatience = clock.after(patienceMs, () => {
    if (state.failure === undefined) change({ ...state, slow: true });
  });

  function change(next: Reaching<F>) {
    state = next;
    options.onChange(next);
  }
  function whenFree(run: () => void) {
    if (held) pending = run;
    else run();
  }
  function stop() {
    cancelWait?.();
    cancelPatience();
    running?.abort();
    running = undefined;
    pending = undefined;
  }
  async function start() {
    cancelWait?.();
    const mine = new AbortController();
    running = mine;
    if (state.next.kind !== "Trying") change({ ...state, next: { kind: "Trying" } });
    const outcome = await options.attempt(tries, mine.signal);
    if (running !== mine) return;
    running = undefined;
    switch (outcome.kind) {
      case "Opened":
        return whenFree(() => {
          stop();
          options.onOpened(outcome.value);
        });
      case "Rejected":
        stop();
        return options.onRejected(outcome.message);
      case "Failed": {
        const delay = Reaching.delayMs(tries);
        tries += 1;
        change({
          ...state,
          failure: outcome.failure,
          next: { kind: "Waiting", atMs: clock.now() + delay },
        });
        cancelWait = clock.after(delay, () => whenFree(() => void start()));
      }
    }
  }
  void start();
  return {
    again: ({ restart = false } = {}) => {
      if (running !== undefined) {
        if (!restart) return;
        running.abort();
        running = undefined;
      }
      // An answer that is only waiting for the viewer is better than another try.
      if (pending === undefined || state.next.kind === "Waiting") whenFree(() => void start());
    },
    hold: (on) => {
      held = on;
      if (on) return;
      const run = pending;
      pending = undefined;
      run?.();
    },
    stop,
  };
}
