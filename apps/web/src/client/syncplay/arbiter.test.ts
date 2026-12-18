import { describe, expect, test } from "bun:test";
import { Schema as S } from "effect";
import raw from "../../../../../spec/conformance/syncplay.vectors.json";
import { Arbiter, Drift } from "./arbiter";
import { ChatLog } from "./social";

const Playback = { commandId: S.Int, paused: S.Boolean, positionMs: S.Finite };
const Vectors = S.Struct({
  drift: S.Struct({
    softThresholdMs: S.Finite,
    hardSeekThresholdMs: S.Finite,
    minRate: S.Finite,
    maxRate: S.Finite,
  }),
  syncplayVectors: S.Array(
    S.Struct({
      id: S.String,
      initial: S.Struct({ localDeviceId: S.String, lastUpdateMs: S.Finite, ...Playback }),
      event: S.Union([
        S.Struct({
          kind: S.Literal("remote_state"),
          nowMs: S.Finite,
          fromDeviceId: S.String,
          ...Playback,
        }),
        S.Struct({ kind: S.Literal("local_seek"), nowMs: S.Finite, positionMs: S.Finite }),
      ]),
      expect: S.Struct({
        accepted: S.Boolean,
        action: S.Literals(["none", "soft_nudge", "hard_seek", "broadcast"]),
        ...Playback,
      }),
    }),
  ),
  socialVectors: S.Array(
    S.Struct({
      id: S.String,
      maxMessages: S.Int,
      events: S.Array(
        S.Struct({
          kind: S.String,
          id: S.String,
          userId: S.Int,
          author: S.optionalKey(S.String),
          body: S.optionalKey(S.String),
          emoji: S.optionalKey(S.String),
          sentAtMs: S.Finite,
        }),
      ),
      expectChatIds: S.Array(S.String),
      expectLastReactionEmoji: S.String,
    }),
  ),
});
const spec = S.decodeUnknownSync(Vectors)(raw);

test("drift thresholds match the conformance spec", () => {
  expect(spec.drift).toEqual({
    softThresholdMs: Drift.softThresholdMs,
    hardSeekThresholdMs: Drift.hardSeekThresholdMs,
    minRate: Drift.minRate,
    maxRate: Drift.maxRate,
  });
});

describe("syncplay conformance vectors", () => {
  for (const vector of spec.syncplayVectors) {
    test(vector.id, () => {
      const step = Arbiter.step(
        { ...vector.initial, authority: { kind: "Confirmed" } },
        vector.event,
      );
      expect({
        accepted: step.accepted,
        action: step.action.kind,
        commandId: step.state.commandId,
        paused: step.state.paused,
        positionMs: step.state.positionMs,
      }).toEqual(vector.expect);
    });
  }
});

describe("social conformance vectors", () => {
  for (const vector of spec.socialVectors) {
    test(vector.id, () => {
      let log = ChatLog.empty(vector.maxMessages);
      let lastEmoji: string | undefined;
      for (const e of vector.events) {
        if (e.kind === "chat" && e.body !== undefined)
          log = ChatLog.append(log, { ...e, author: e.author ?? "", body: e.body });
        if (e.kind === "reaction") lastEmoji = e.emoji;
      }
      expect(log.messages.map((m) => m.id)).toEqual([...vector.expectChatIds]);
      expect(lastEmoji).toBe(vector.expectLastReactionEmoji);
    });
  }
});

describe("claims and races", () => {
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

  test("our own echo confirms the claim without a redundant seek", () => {
    const claimed = Arbiter.step(base, { kind: "local_seek", nowMs: 0, positionMs: 30_000 });
    const echo = Arbiter.step(claimed.state, {
      kind: "remote_state",
      nowMs: 5,
      fromDeviceId: "alice",
      commandId: 1,
      paused: true,
      positionMs: 30_000,
    });
    expect(echo).toMatchObject({ accepted: false, action: { kind: "none" } });
    expect(echo.state.authority.kind).toBe("Confirmed");
  });

  test("heartbeats correct measured drift: nudge under 400ms, hard seek above", () => {
    const playing = { ...base, paused: false, commandId: 4, positionMs: 10_000 };
    const heartbeat = (localPositionMs: number) =>
      Arbiter.step(playing, {
        kind: "remote_state",
        nowMs: 0,
        fromDeviceId: "bob",
        commandId: 4,
        paused: false,
        positionMs: 10_000,
        localPositionMs,
      });
    expect(heartbeat(9_900).action).toEqual({ kind: "soft_nudge", driftMs: 100, rate: 1.03 });
    expect(heartbeat(10_050).action).toEqual({ kind: "soft_nudge", driftMs: -50, rate: 0.975 });
    expect(heartbeat(10_030).action.kind).toBe("none");
    expect(heartbeat(9_000).action).toEqual({
      kind: "hard_seek",
      driftMs: 1000,
      positionMs: 10_000,
    });
    expect(heartbeat(9_000).state.commandId).toBe(4);
  });
});
