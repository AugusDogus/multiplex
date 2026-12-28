import { expect, test } from "bun:test";
import { type Clock, type Outcome, type Reaching, reconnect } from "./reconnect";

type Try = Outcome<string, string>;

/** A clock moved by hand, and tries answered by hand. */
function setup() {
  let now = 0;
  const timers = new Set<{ at: number; fn: () => void }>();
  const clock: Clock = {
    now: () => now,
    after: (ms, fn) => {
      const timer = { at: now + ms, fn };
      timers.add(timer);
      return () => timers.delete(timer);
    },
  };
  const tries: { answer: (outcome: Try) => Promise<void>; signal: AbortSignal; at: number }[] = [];
  const seen: Reaching<string>[] = [];
  const ends: string[] = [];
  const link = reconnect<string, string>({
    attempt: (_, signal) =>
      new Promise((resolve) => {
        tries.push({
          signal,
          at: now,
          answer: async (outcome) => {
            resolve(outcome);
            await Bun.sleep(0);
          },
        });
      }),
    onChange: (state) => seen.push(state),
    onOpened: (value) => ends.push(`opened ${value}`),
    onRejected: (message) => ends.push(`rejected ${message}`),
    clock,
  });
  const pass = (ms: number) => {
    const until = now + ms;
    for (;;) {
      const next = [...timers].filter((t) => t.at <= until).toSorted((a, b) => a.at - b.at)[0];
      if (next === undefined) break;
      timers.delete(next);
      now = next.at;
      next.fn();
    }
    now = until;
  };
  const fail = () => tries.at(-1)?.answer({ kind: "Failed", failure: "off" });
  const open = () => tries.at(-1)?.answer({ kind: "Opened", value: "Haus" });
  return { link, pass, tries, seen, ends, fail, open };
}

test("tries again after 3 s, then twice as long each time, up to a minute", async () => {
  const { pass, tries, fail, open, ends, seen } = setup();
  for (const wait of [3, 6, 12, 24, 48, 60, 60]) {
    // oxlint-disable-next-line no-await-in-loop
    await fail();
    const before = tries.length;
    pass(wait * 1000 - 1);
    expect(tries).toHaveLength(before);
    pass(1);
    expect(tries).toHaveLength(before + 1);
  }
  await open();
  expect(ends).toEqual(["opened Haus"]);
  // The first try failed at once, so there was never a reason to call it slow.
  expect(seen.some((state) => state.slow)).toBe(false);
  pass(600_000);
  expect(tries).toHaveLength(8);
});

test("a first try without an answer is called slow after six seconds, and goes on", async () => {
  const { pass, tries, seen, open, ends } = setup();
  pass(5_999);
  expect(seen).toEqual([]);
  pass(1);
  expect(seen).toEqual([{ slow: true, next: { kind: "Trying" } }]);
  expect(tries).toHaveLength(1);
  await open();
  expect(ends).toEqual(["opened Haus"]);
});

test("a refused sign-in ends it", async () => {
  const { pass, tries, ends } = setup();
  await tries[0]?.answer({ kind: "Rejected", message: "401" });
  pass(600_000);
  expect(ends).toEqual(["rejected 401"]);
  expect(tries).toHaveLength(1);
});

test("the network coming back gives up on the try from before it, others wait for theirs", async () => {
  const { link, pass, tries, fail } = setup();
  link.again();
  expect(tries).toHaveLength(1);
  link.again({ restart: true });
  expect(tries).toHaveLength(2);
  expect(tries[0]?.signal.aborted).toBe(true);
  // The one given up on has nothing to say any more.
  await tries[0]?.answer({ kind: "Opened", value: "stale" });
  await fail();
  pass(1000);
  link.again();
  expect(tries).toHaveLength(3);
  await fail();
  // The timer of the try before went with it.
  pass(2_000);
  expect(tries).toHaveLength(3);
});

test("nothing moves under a viewer who is choosing, and it goes on once they are done", async () => {
  const { link, pass, tries, fail, open, ends } = setup();
  await fail();
  link.hold(true);
  pass(60_000);
  expect(tries).toHaveLength(1);
  link.hold(false);
  expect(tries).toHaveLength(2);
  link.hold(true);
  await open();
  expect(ends).toEqual([]);
  link.again();
  expect(tries).toHaveLength(2);
  link.hold(false);
  expect(ends).toEqual(["opened Haus"]);
});

test("stopping ends the tries and drops their answers", async () => {
  const { link, pass, tries, open, ends } = setup();
  link.stop();
  await open();
  pass(600_000);
  expect(tries[0]?.signal.aborted).toBe(true);
  expect(ends).toEqual([]);
  expect(tries).toHaveLength(1);
});
