/** A clock that a test moves by hand, for what waits and tries again. */
import type { Clock } from "./reconnect";

export function testClock() {
  let now = 0;
  const timers = new Set<{ readonly at: number; readonly fn: () => void }>();
  const clock: Clock = {
    now: () => now,
    after: (ms, fn) => {
      const timer = { at: now + ms, fn };
      timers.add(timer);
      return () => timers.delete(timer);
    },
  };
  /** Lets `ms` pass, with whatever is due meanwhile and what follows from that. */
  const pass = async (ms: number) => {
    await Bun.sleep(0);
    const until = now + ms;
    for (;;) {
      const next = [...timers].filter((t) => t.at <= until).toSorted((a, b) => a.at - b.at)[0];
      if (next === undefined) break;
      timers.delete(next);
      now = next.at;
      next.fn();
      // oxlint-disable-next-line no-await-in-loop
      await Bun.sleep(0);
    }
    now = until;
  };
  return { clock, pass };
}
