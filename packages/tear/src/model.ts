import { Schema as S } from "effect";

const n = S.Int.check(S.isGreaterThanOrEqualTo(0));
const id = S.NonEmptyString;
const common = { paused: S.Boolean, commandId: n, positionMs: n };
const initial = S.Struct({
  ...common,
  localDeviceId: id,
  authority: S.Literals(["claimed", "confirmed"]),
  lastUpdateMs: n,
  playbackRate: S.optionalKey(S.Finite),
});
const Event = S.Union([
  S.Struct({
    ...common,
    kind: S.Literal("remote_state"),
    fromDeviceId: id,
    nowMs: n,
    localPositionMs: S.optionalKey(n),
  }),
  S.Struct({ kind: S.Literal("local_seek"), positionMs: n, nowMs: n }),
]);
const candidate = S.Struct({
  plexUserId: n,
  deviceId: id,
  canCreateRoom: S.Boolean,
  isPresent: S.Boolean,
});
const social = { id, userId: n, sentAtMs: n };
const message = S.Union([
  S.Struct({ ...social, kind: S.Literal("chat"), author: id, body: id }),
  S.Struct({ ...social, kind: S.Literal("reaction"), emoji: id }),
]);
const vector = { id, description: S.String };
export const Suite = S.Struct({
  version: S.Literal("2.1.0"),
  protocolVersion: S.Literal("1.6.4"),
  drift: S.Struct({
    softThresholdMs: n,
    hardSeekThresholdMs: n,
    minRate: S.Finite,
    maxRate: S.Finite,
    formula: S.Literal("proportional_to_hard_seek_span"),
    pausedSeekThresholdMs: S.Literal(0),
  }),
  rotation: S.Struct({
    advanceLeadSeconds: n,
    minPlaybackSeconds: n,
    endThresholdSeconds: S.Finite,
    createStaggerMs: n,
    everyoneJoinedGraceMs: n,
    maxRoomAgeMs: n,
  }),
  syncplayVectors: S.NonEmptyArray(
    S.Struct({
      ...vector,
      initial,
      event: Event,
      expect: S.Struct({
        ...common,
        accepted: S.Boolean,
        playbackRate: S.Finite,
        action: S.Literals(["none", "hard_seek", "soft_nudge", "broadcast"]),
      }),
    }),
  ),
  leaderElectionVectors: S.NonEmptyArray(
    S.Struct({ ...vector, participants: S.Array(candidate), expectOrder: S.Array(id) }),
  ),
  socialVectors: S.NonEmptyArray(
    S.Struct({
      ...vector,
      maxMessages: n,
      events: S.Array(message),
      expectChatIds: S.Array(id),
      expectLastReactionEmoji: S.NullOr(id),
    }),
  ),
});
export type Suite = typeof Suite.Type;
export type Playback = typeof initial.Type;
export function apply(state: Playback, input: typeof Event.Type, drift: Suite["drift"]) {
  const { positionMs, nowMs } = input;
  if (input.kind === "local_seek") {
    return {
      state: {
        ...state,
        authority: "claimed",
        positionMs,
        lastUpdateMs: nowMs,
        commandId: state.commandId + 1,
        playbackRate: 1,
      },
      accepted: true,
      action: "broadcast",
    } as const;
  }
  const { commandId, paused, fromDeviceId } = input;
  if (commandId < state.commandId) {
    return { state, accepted: false, action: "none", reason: "stale" } as const;
  }
  if (
    commandId === state.commandId &&
    state.authority === "claimed" &&
    fromDeviceId === state.localDeviceId
  ) {
    return {
      state: { ...state, authority: "confirmed" },
      accepted: false,
      action: "none",
      reason: "self_echo",
    } as const;
  }
  const elapsed = state.paused ? 0 : Math.max(0, nowMs - state.lastUpdateMs);
  const local = input.localPositionMs ?? state.positionMs + elapsed;
  const delta = positionMs - local;
  const gap = Math.abs(delta);
  const hard =
    paused !== state.paused ||
    (paused && gap > drift.pausedSeekThresholdMs) ||
    gap > drift.hardSeekThresholdMs;
  const action = hard ? "hard_seek" : gap > drift.softThresholdMs ? "soft_nudge" : "none";
  const rate =
    action === "soft_nudge"
      ? Math.max(
          drift.minRate,
          Math.min(drift.maxRate, 1 + (delta / drift.hardSeekThresholdMs) * 0.03),
        )
      : 1;
  return {
    state: {
      ...state,
      authority: "confirmed",
      commandId,
      paused,
      positionMs,
      lastUpdateMs: nowMs,
      playbackRate: rate,
    },
    accepted: true,
    action,
  } as const;
}
export function order(participants: readonly (typeof candidate.Type)[]) {
  return participants
    .filter((p) => p.isPresent)
    .toSorted(
      (a, b) =>
        Number(b.canCreateRoom) - Number(a.canCreateRoom) ||
        a.plexUserId - b.plexUserId ||
        (a.deviceId < b.deviceId ? -1 : a.deviceId > b.deviceId ? 1 : 0),
    );
}
export function socialLog(capacity: number) {
  const chats = new Map<string, string>();
  const reactions = new Map<string, string>();
  function append(event: typeof message.Type) {
    const ring = event.kind === "chat" ? chats : reactions;
    if (ring.has(event.id)) return;
    ring.set(event.id, event.kind === "chat" ? event.body : event.emoji);
    if (ring.size > capacity) ring.delete(ring.keys().next().value ?? "");
  }
  return { chats, reactions, append };
}

export function log(events: readonly (typeof message.Type)[], capacity: number) {
  const { chats, reactions, append } = socialLog(capacity);
  for (const event of events) append(event);
  return { chats, reactions };
}
