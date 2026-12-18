import { describe, expect, test } from "bun:test";
import { Schema as S } from "effect";
import raw from "../../../../../spec/conformance/syncplay.vectors.json";
import { Arbiter, type ArbiterStep, Drift } from "./arbiter";
import { LeaderElection } from "./leader";
import { ChatLog, ReactionSeen } from "./social";

const Playback = { commandId: S.Int, paused: S.Boolean, positionMs: S.Finite };
const Vectors = S.Struct({
  version: S.Literal("2.1.0"),
  drift: S.Struct({
    softThresholdMs: S.Finite,
    hardSeekThresholdMs: S.Finite,
    minRate: S.Finite,
    maxRate: S.Finite,
    pausedSeekThresholdMs: S.Finite,
  }),
  syncplayVectors: S.Array(
    S.Struct({
      id: S.String,
      initial: S.Struct({
        localDeviceId: S.String,
        lastUpdateMs: S.Finite,
        authority: S.Literals(["confirmed", "claimed"]),
        playbackRate: S.optionalKey(S.Finite),
        ...Playback,
      }),
      event: S.Union([
        S.Struct({
          kind: S.Literal("remote_state"),
          nowMs: S.Finite,
          fromDeviceId: S.String,
          localPositionMs: S.optionalKey(S.Finite),
          ...Playback,
        }),
        S.Struct({ kind: S.Literal("local_seek"), nowMs: S.Finite, positionMs: S.Finite }),
      ]),
      expect: S.Struct({
        accepted: S.Boolean,
        action: S.Literals(["none", "soft_nudge", "hard_seek", "broadcast"]),
        playbackRate: S.Finite,
        ...Playback,
      }),
    }),
  ),
  leaderElectionVectors: S.Array(
    S.Struct({
      id: S.String,
      participants: S.Array(
        S.Struct({
          plexUserId: S.Int,
          deviceId: S.String,
          canCreateRoom: S.Boolean,
          isPresent: S.Boolean,
        }),
      ),
      expectOrder: S.Array(S.String),
    }),
  ),
  socialVectors: S.Array(
    S.Struct({
      id: S.String,
      maxMessages: S.Int,
      events: S.Array(
        S.Union([
          S.Struct({
            kind: S.Literal("chat"),
            id: S.String,
            userId: S.Int,
            author: S.String,
            body: S.String,
            sentAtMs: S.Finite,
          }),
          S.Struct({
            kind: S.Literal("reaction"),
            id: S.String,
            userId: S.Int,
            emoji: S.String,
            sentAtMs: S.Finite,
          }),
        ]),
      ),
      expectChatIds: S.Array(S.String),
      expectLastReactionEmoji: S.String,
    }),
  ),
});
const spec = S.decodeUnknownSync(Vectors)(raw);

const project = (step: ArbiterStep) => ({
  accepted: step.accepted,
  action: step.action.kind,
  commandId: step.state.commandId,
  paused: step.state.paused,
  positionMs: step.state.positionMs,
  playbackRate: Number(step.state.playbackRate.toFixed(6)),
});

test("drift thresholds match the conformance spec", () => {
  expect(spec.drift).toEqual({
    softThresholdMs: Drift.softThresholdMs,
    hardSeekThresholdMs: Drift.hardSeekThresholdMs,
    minRate: Drift.minRate,
    maxRate: Drift.maxRate,
    pausedSeekThresholdMs: Drift.pausedSeekThresholdMs,
  });
});

describe("syncplay conformance vectors", () => {
  test("all eleven syncplay vectors are present", () =>
    expect(spec.syncplayVectors).toHaveLength(11));
  for (const vector of spec.syncplayVectors) {
    test(vector.id, () => {
      const { authority, playbackRate = 1, ...initial } = vector.initial;
      const step = Arbiter.step(
        {
          ...initial,
          playbackRate,
          authority: { kind: authority === "claimed" ? "Claimed" : "Confirmed" },
        },
        vector.event,
      );
      expect(project(step)).toEqual(vector.expect);
      if (step.action.kind === "soft_nudge")
        expect(step.action.rate).toBeCloseTo(vector.expect.playbackRate, 9);
    });
  }
});

describe("leader election conformance vectors", () => {
  for (const vector of spec.leaderElectionVectors)
    test(vector.id, () => {
      expect(LeaderElection.order(vector.participants).map((p) => p.deviceId)).toEqual([
        ...vector.expectOrder,
      ]);
    });
});

describe("social conformance vectors", () => {
  for (const vector of spec.socialVectors) {
    test(vector.id, () => {
      let log = ChatLog.empty(vector.maxMessages);
      let lastEmoji: string | undefined;
      for (const e of vector.events) {
        if (e.kind === "chat") log = ChatLog.append(log, e);
        else lastEmoji = e.emoji;
      }
      expect(log.messages.map((m) => m.id)).toEqual([...vector.expectChatIds]);
      expect(lastEmoji).toBe(vector.expectLastReactionEmoji);
    });
  }
});

describe("ReactionSeen", () => {
  test("deduplicates replayed reaction ids", () => {
    const seen = ReactionSeen.add(ReactionSeen.empty(4), "r1");
    expect(ReactionSeen.has(seen, "r1")).toBe(true);
    expect(ReactionSeen.has(seen, "r2")).toBe(false);
  });

  test("forgets the oldest id once bounded capacity is exceeded", () => {
    let seen = ReactionSeen.empty(2);
    for (const id of ["r1", "r2", "r3"]) seen = ReactionSeen.add(seen, id);
    expect(seen.ids).toEqual(["r2", "r3"]);
    expect(ReactionSeen.has(seen, "r1")).toBe(false);
  });
});

describe("claims, heartbeats and nudges", () => {
  const base = Arbiter.initial("alice", 0);

  test("a lost race at the same commandId adopts the winner", () => {
    const claimed = Arbiter.step(base, { kind: "local_seek", nowMs: 0, positionMs: 30_000 });
    expect(claimed.action).toEqual({
      kind: "broadcast",
      commandId: 1,
      paused: true,
      positionMs: 30_000,
    });
    const lost = Arbiter.step(claimed.state, {
      kind: "remote_state",
      nowMs: 10,
      fromDeviceId: "bob",
      commandId: 1,
      paused: true,
      positionMs: 75_000,
    });
    expect(lost.accepted).toBe(true);
    expect(lost.state).toMatchObject({
      commandId: 1,
      positionMs: 75_000,
      authority: { kind: "Confirmed" },
    });
    expect(lost.action).toMatchObject({ kind: "hard_seek", positionMs: 75_000 });
  });

  test("heartbeats without a measured position use the projected timeline", () => {
    const playing = { ...base, paused: false, commandId: 4, positionMs: 10_000 };
    const step = Arbiter.step(playing, {
      kind: "remote_state",
      nowMs: 1_000,
      fromDeviceId: "bob",
      commandId: 4,
      paused: false,
      positionMs: 11_000,
    });
    expect(step).toMatchObject({ accepted: true, action: { kind: "none" } });
    expect(step.state.lastUpdateMs).toBe(1_000);
  });

  test("measured heartbeats hard-seek above 400ms without bumping the counter", () => {
    const playing = { ...base, paused: false, commandId: 4, positionMs: 10_000 };
    const step = Arbiter.step(playing, {
      kind: "remote_state",
      nowMs: 0,
      fromDeviceId: "bob",
      commandId: 4,
      paused: false,
      positionMs: 10_000,
      localPositionMs: 9_000,
    });
    expect(step.action).toEqual({ kind: "hard_seek", driftMs: 1000, positionMs: 10_000 });
    expect(step.state).toMatchObject({ commandId: 4, playbackRate: 1 });
  });

  test("negative drift slows down proportionally", () => {
    expect(Arbiter.correct(10_000, 10_200, false, false)).toEqual({
      kind: "soft_nudge",
      driftMs: -200,
      rate: 0.985,
    });
  });

  test("a soft nudge holds its rate for a bounded time, then returns to 1.0x", () => {
    const nudge = Arbiter.correct(10_200, 10_000, false, false);
    if (nudge.kind !== "soft_nudge") throw new Error("expected soft_nudge");
    const holdMs = Arbiter.nudgeDurationMs(nudge);
    // At 1.015x for holdMs, the player gains exactly the 200ms drift.
    expect(holdMs * (nudge.rate - 1)).toBeCloseTo(200, 6);
    expect(holdMs).toBeLessThanOrEqual(Drift.hardSeekThresholdMs / (Drift.maxRate - 1));
  });
});
