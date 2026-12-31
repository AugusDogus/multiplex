import { expect, test } from "bun:test";
import { StreamCut, type StreamLoss } from "../components/ui/streamLoss";
import { StreamRecovery } from "./streamRecovery";
import { testClock } from "./testClock";

const why = { text: "The film stopped." };
const pause = () => Bun.sleep(0);

/** A player whose stream breaks off, and a server that is there or not, as the test says. */
function setup() {
  const { clock, pass } = testClock();
  const did: string[] = [];
  const server = { answers: true, opens: true };
  const player = { leftSeconds: 0, renews: false };
  const listeners = new Set<() => void>();
  let waiting = 0;
  const returns = { times: 0 };
  const recovery = StreamRecovery.make({
    clock,
    server: {
      settled: () => Promise.resolve(server.answers ? "Answers" : "Gone"),
      subscribe: (listener) => {
        listeners.add(listener);
        return () => void listeners.delete(listener);
      },
      standing: () => (server.answers ? "Answers" : "Gone"),
      wait: () => {
        waiting += 1;
        return () => {
          waiting -= 1;
        };
      },
      hurry: () => did.push("hurried"),
    },
    reopen: () => {
      did.push(`opened at ${clock.now() / 1000}`);
      return Promise.resolve(server.opens ? undefined : why);
    },
    leftSeconds: () => player.leftSeconds,
    onReturn: () => {
      returns.times += 1;
    },
  });
  const lost = (kind: StreamLoss["kind"], isFatal = true) =>
    recovery.lost({
      kind,
      isFatal,
      problem: why,
      rest: () => did.push("rests"),
      ...(kind === "Stuck" ? {} : { carryOn: () => did.push("carries on") }),
      ...(player.renews ? { renew: () => did.push(`made anew at ${clock.now() / 1000}`) } : {}),
    });
  const turn = async (answers: boolean) => {
    server.answers = answers;
    for (const listener of listeners) listener();
    await pause();
  };
  const isWaiting = () => waiting > 0;
  return { recovery, server, player, did, returns, lost, turn, pass, isWaiting };
}

test("a stream that the server dropped is opened again at once, but not when it drops again", async () => {
  const { lost, did, pass } = setup();
  expect(lost("Dropped")).toBe(true);
  await pause();
  expect(did).toEqual(["rests", "opened at 0"]);
  await pass(5_000);
  expect(lost("Dropped")).toBe(false);
  await pass(295_000);
  expect(lost("Dropped")).toBe(true);
});

test("one lost request is hls.js's to ask for again, and nobody hears of it", async () => {
  const { recovery, lost, did, isWaiting } = setup();
  lost("Unanswered", false);
  await pause();
  expect(did).toEqual([]);
  expect(recovery.state()).toEqual({ kind: "Flowing" });
  expect(isWaiting()).toBe(false);
});

test("when hls.js gives up on a server that answers, it goes on once, then anew, and then not", async () => {
  const { recovery, lost, did } = setup();
  for (let times = 0; times < 3; times += 1) {
    lost("Unanswered");
    // oxlint-disable-next-line no-await-in-loop
    await pause();
  }
  expect(did).toEqual(["carries on", "rests", "opened at 0"]);
  expect(recovery.state()).toEqual({ kind: "GaveUp", problem: why });
});

test("while the server is gone it is waited for, and the stream it still has goes on", async () => {
  const { recovery, server, lost, turn, did, isWaiting } = setup();
  server.answers = false;
  lost("Unanswered", false);
  await pause();
  expect(recovery.state()).toEqual({ kind: "Away" });
  expect(isWaiting()).toBe(true);
  expect(did).toEqual(["rests"]);
  // What else fails meanwhile is the same news.
  lost("Unanswered");
  await turn(true);
  expect(did).toEqual(["rests", "carries on"]);
  expect(recovery.state()).toEqual({ kind: "Flowing" });
  expect(isWaiting()).toBe(false);
});

test("a server that restarted has forgotten the stream, and needs up to four openings for another", async () => {
  const { recovery, server, lost, turn, pass, did } = setup();
  server.answers = false;
  lost("Unanswered");
  await pause();
  await turn(true);
  for (let times = 0; times < 5; times += 1) {
    lost("Dropped");
    // oxlint-disable-next-line no-await-in-loop
    await pass(9_000);
  }
  expect(did.filter((what) => what.startsWith("opened"))).toEqual([
    "opened at 0",
    "opened at 12",
    "opened at 24",
    "opened at 36",
  ]);
  expect(recovery.state()).toEqual({ kind: "GaveUp", problem: why });
});

test("the openings are 3, 6 and 9 seconds apart", async () => {
  const { server, lost, turn, pass, did } = setup();
  server.answers = false;
  lost("Unanswered");
  await pause();
  await turn(true);
  lost("Dropped");
  await pause();
  // Each of them fails as soon as it is there.
  for (const wait of [3_000, 6_000, 9_000]) {
    lost("Dropped");
    // oxlint-disable-next-line no-await-in-loop
    await pass(wait);
  }
  expect(did.slice(2)).toEqual([
    "rests",
    "opened at 0",
    "rests",
    "opened at 3",
    "rests",
    "opened at 9",
    "rests",
    "opened at 18",
  ]);
});

test("what is loaded is played before a stream is opened in its place", async () => {
  const { recovery, server, player, lost, turn, pass, did } = setup();
  server.answers = false;
  player.leftSeconds = 60;
  lost("Unanswered");
  await pause();
  await turn(true);
  lost("Dropped");
  await pass(30_000);
  expect(did.some((what) => what.startsWith("opened"))).toBe(false);
  expect(recovery.state().kind).toBe("Opening");
  player.leftSeconds = 1;
  await pass(1_000);
  expect(did.at(-1)).toBe("opened at 30.5");
});

test("after an outage the first piece that does not come means that the stream is forgotten", async () => {
  for (const kind of ["Unanswered", "Refused", "Dropped"] as const) {
    const { server, lost, turn, did } = setup();
    server.answers = false;
    lost("Unanswered", false);
    // oxlint-disable-next-line no-await-in-loop
    await pause();
    // oxlint-disable-next-line no-await-in-loop
    await turn(true);
    lost(kind, false);
    // oxlint-disable-next-line no-await-in-loop
    await pause();
    expect(did).toEqual(["rests", "carries on", "rests", "opened at 0"]);
  }
});

test("a stream that goes on after an outage is left alone, also when a later piece is lost", async () => {
  const { recovery, server, lost, turn, did } = setup();
  server.answers = false;
  lost("Unanswered", false);
  await pause();
  await turn(true);
  // Slow is not lost.
  lost("Stuck", false);
  await pause();
  recovery.flows();
  lost("Unanswered", false);
  await pause();
  expect(did).toEqual(["rests", "carries on"]);
  expect(recovery.state()).toEqual({ kind: "Flowing" });
});

test("while enough is loaded the stream is made anew behind it, and no other is opened", async () => {
  const { recovery, server, player, lost, turn, pass, did } = setup();
  Object.assign(player, { leftSeconds: 60, renews: true });
  server.answers = false;
  lost("Unanswered", false);
  await pause();
  await turn(true);
  // The first pieces of the new one are not there for some seconds either.
  for (const wait of [0, 3_000, 6_000]) {
    lost("Refused", false);
    // oxlint-disable-next-line no-await-in-loop
    await pass(wait);
  }
  expect(did.filter((what) => what !== "rests")).toEqual([
    "carries on",
    "made anew at 0",
    "made anew at 3",
    "made anew at 9",
  ]);
  recovery.flows();
  expect(recovery.state()).toEqual({ kind: "Flowing" });
  await pass(60_000);
  expect(did.filter((what) => what.startsWith("opened"))).toEqual([]);
});

test("one that cannot be made anew before the picture stops is opened in its place", async () => {
  const { server, player, lost, turn, pass, did } = setup();
  Object.assign(player, { leftSeconds: 60, renews: true });
  server.answers = false;
  lost("Unanswered", false);
  await pause();
  await turn(true);
  for (let times = 0; times < 6; times += 1) {
    lost("Refused", false);
    // oxlint-disable-next-line no-await-in-loop
    await pass(9_000);
  }
  expect(did.filter((what) => what.startsWith("made"))).toHaveLength(4);
  expect(did.some((what) => what.startsWith("opened"))).toBe(false);
  player.leftSeconds = 0;
  await pass(500);
  expect(did.at(-1)).toStartWith("opened");
});

test("a stream made anew that sends nothing for ten seconds is made anew again", async () => {
  const { player, lost, pass, did } = setup();
  Object.assign(player, { leftSeconds: 60, renews: true });
  lost("Dropped", false);
  await pass(13_000);
  expect(did).toEqual(["rests", "made anew at 0", "rests", "made anew at 13"]);
});

test("the server's hidden answer after a long pause ends the stream, once in 30 seconds", async () => {
  const { recovery, player, lost, pass, did } = setup();
  Object.assign(player, { leftSeconds: 60, renews: true });
  lost("Refused", false);
  await pause();
  expect(did).toEqual(["rests", "made anew at 0"]);
  recovery.flows();
  lost("Refused", false);
  await pause();
  expect(did).toHaveLength(2);
  expect(recovery.state()).toEqual({ kind: "Flowing" });
  await pass(31_000);
  lost("Refused", false);
  await pause();
  expect(did.at(-1)).toBe("made anew at 31");
});

test("a stream that plays again for a while starts the count anew", async () => {
  const { recovery, server, lost, turn, pass, did } = setup();
  server.answers = false;
  lost("Unanswered");
  await pause();
  await turn(true);
  lost("Dropped");
  await pause();
  recovery.flows();
  expect(recovery.state()).toEqual({ kind: "Flowing" });
  // Its first piece came and the second did not: the server is still getting ready.
  await pass(1_000);
  lost("Dropped");
  await pass(3_000);
  expect(did.filter((what) => what.startsWith("opened"))).toHaveLength(2);
  recovery.flows();
  await pass(31_000);
  // An outage long ago: the ordinary rule again.
  expect(lost("Dropped")).toBe(true);
  await pause();
  expect(lost("Dropped")).toBe(false);
});

test("a file that broke off is opened again, since it cannot carry on", async () => {
  const { recovery, server, turn, did } = setup();
  server.answers = false;
  recovery.lost({ kind: "Unanswered", isFatal: true, problem: why });
  await pause();
  await turn(true);
  await pause();
  expect(did).toEqual(["opened at 0"]);
});

test("a picture that stands still has the server looked at, and a slow one is left alone", async () => {
  const { recovery, server, lost, did } = setup();
  lost("Stuck", false);
  await pause();
  expect(did).toEqual([]);
  expect(recovery.state()).toEqual({ kind: "Flowing" });
  server.answers = false;
  lost("Stuck", false);
  await pause();
  expect(recovery.state()).toEqual({ kind: "Away" });
});

test("ten minutes after the picture stopped nobody waits any more, and Try Again does", async () => {
  const { recovery, server, lost, turn, pass, did, isWaiting } = setup();
  server.answers = false;
  lost("Unanswered");
  await pause();
  // It still played for five minutes.
  await pass(300_000);
  recovery.stands(true);
  await pass(599_000);
  expect(recovery.state()).toEqual({ kind: "Away" });
  await pass(1_000);
  expect(recovery.state()).toEqual({ kind: "GaveUp", problem: why });
  expect(isWaiting()).toBe(false);
  server.answers = true;
  void recovery.again();
  await pause();
  expect(did.at(-1)).toBe("opened at 900");
  await turn(true);
});

test("Try Again looks at once while the server is waited for", async () => {
  const { recovery, server, lost, did } = setup();
  server.answers = false;
  lost("Unanswered");
  await pause();
  void recovery.again();
  expect(did).toContain("hurried");
});

test("the server goes away again while the stream is opened", async () => {
  const { recovery, server, lost, turn, did } = setup();
  server.answers = false;
  lost("Unanswered");
  await pause();
  Object.assign(server, { opens: false });
  await turn(true);
  server.answers = false;
  lost("Dropped");
  await pause();
  await pause();
  expect(recovery.state()).toEqual({ kind: "Away" });
  server.opens = true;
  // The old stream is no more, so there is nothing to carry on with.
  await turn(true);
  expect(did.filter((what) => what.startsWith("opened"))).toHaveLength(2);
});

test("the player hears once that the picture runs again after an outage", async () => {
  const { recovery, server, lost, turn, returns } = setup();
  recovery.runs();
  server.answers = false;
  lost("Unanswered");
  await pause();
  // The old stream has nothing more to say.
  recovery.runs();
  expect(recovery.isStill()).toBe(false);
  await turn(true);
  // What has come still has to be decoded.
  recovery.flows();
  expect([returns.times, recovery.isStill()]).toEqual([0, true]);
  recovery.runs();
  recovery.runs();
  expect([returns.times, recovery.isStill()]).toEqual([1, false]);
});

test("a picture that never stopped has nothing to return to", async () => {
  const { recovery, server, player, lost, turn, returns } = setup();
  player.leftSeconds = 60;
  server.answers = false;
  lost("Unanswered", false);
  await pause();
  await turn(true);
  expect(recovery.isStill()).toBe(false);
  recovery.flows();
  recovery.runs();
  expect(returns.times).toBe(0);
});

test("a closed player asks nothing more", async () => {
  const { recovery, server, lost, turn, pass, did, isWaiting } = setup();
  server.answers = false;
  lost("Unanswered");
  await pause();
  recovery.stop();
  expect(isWaiting()).toBe(false);
  await turn(true);
  await pass(60_000);
  expect(did).toEqual(["rests"]);
});

test("a stream that ends well before its film did was cut off", () => {
  expect(StreamCut.is(400, 888)).toBe(true);
  // The two always differ a little.
  expect(StreamCut.is(884, 888)).toBe(false);
  expect(StreamCut.is(5_200, 5_400)).toBe(false);
  // Some do not say how long they are.
  expect(StreamCut.is(400, undefined)).toBe(false);
});
