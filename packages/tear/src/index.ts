import { Schema as S } from "effect";
import { isDeepStrictEqual } from "node:util";
import raw from "../../../spec/conformance/syncplay.vectors.json";
import { Suite, apply, order, log } from "./model";
export { simulateTimeline } from "./timeline.tear";
export { simulateChaos } from "./chaos.tear";
export { simulate } from "./syncplay.tear";

// Unknown event kinds and newly added vector groups must fail loudly instead of being skipped.
export const suite = S.decodeUnknownSync(Suite, { onExcessProperty: "error" })(raw);
export const vectors = [
  ...suite.syncplayVectors,
  ...suite.leaderElectionVectors,
  ...suite.socialVectors,
];
export function verify(input: Suite = suite) {
  const failures: string[] = [];
  let total = 0;
  function check(id: string, actual: unknown, expected: unknown) {
    total++;
    if (!isDeepStrictEqual(actual, expected)) failures.push(id);
  }
  for (const v of input.syncplayVectors) {
    const {
      accepted,
      action,
      state: { commandId, paused, positionMs, playbackRate = 1 },
    } = apply(v.initial, v.event, input.drift);
    check(v.id, { accepted, action, commandId, paused, positionMs, playbackRate }, v.expect);
  }
  for (const v of input.leaderElectionVectors) {
    check(
      v.id,
      order(v.participants).map((p) => p.deviceId),
      v.expectOrder,
    );
  }
  for (const v of input.socialVectors) {
    const { chats, reactions } = log(v.events, v.maxMessages);
    check(
      v.id,
      { ids: [...chats.keys()], emoji: [...reactions.values()].at(-1) ?? null },
      { ids: v.expectChatIds, emoji: v.expectLastReactionEmoji },
    );
  }
  return { total, passed: total - failures.length, failures };
}
