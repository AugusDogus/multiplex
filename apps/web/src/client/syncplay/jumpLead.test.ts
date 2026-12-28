import { expect, test } from "bun:test";
import { Arbiter, type ArbiterState } from "./arbiter";
import { JumpLead } from "./jumpLead";

/**
 * Half a minute of ticks for a player that needs `resumeMs` to go on after each jump, the last of
 * them for all that follow: how far behind the room it was at each landing.
 */
function landings(...resumeMs: readonly number[]) {
  let room: ArbiterState = { ...Arbiter.initial("me", 0), commandId: 3, paused: false };
  let lead: JumpLead = JumpLead.none;
  let target = 0;
  let goesOnAt = 0;
  const behind: number[] = [];
  for (let nowMs = 1_000; nowMs <= 30_000; nowMs += 1_000) {
    const positionMs = 10_000 + nowMs;
    const playerMs = nowMs < goesOnAt ? undefined : target + nowMs - goesOnAt;
    const step = Arbiter.step(room, {
      kind: "remote_state",
      nowMs,
      fromDeviceId: "host",
      commandId: 3,
      paused: false,
      positionMs,
      ...(playerMs === undefined ? {} : { localPositionMs: playerMs }),
    });
    room = step.state;
    const aimed = JumpLead.aim(lead, step, playerMs);
    lead = aimed.lead;
    if (aimed.action.kind !== "hard_seek") continue;
    target = aimed.action.positionMs;
    goesOnAt = nowMs + (resumeMs[Math.min(behind.length, resumeMs.length - 1)] ?? 0);
    behind.push(10_000 + goesOnAt - target);
  }
  return behind;
}

test("a player that is slow to go on after a jump still catches up", () => {
  // Near enough at once.
  expect(landings(200)).toEqual([200]);
  // The third jump knows what the second lost.
  expect(landings(1_300)).toEqual([1_300, 1_300, 0]);
  expect(landings(4_500)).toEqual([4_500, 4_500, 0]);
  // A slow fetch says nothing about the jump after it.
  expect(landings(4_000, 200)).toEqual([4_000, 200]);
});

test("a new command starts without the lead of the one before it", () => {
  const room = { ...Arbiter.initial("me", 0), commandId: 3, paused: false, positionMs: 60_000 };
  const late = { kind: "hard_seek", driftMs: 4_000, positionMs: 60_000 } as const;
  const slow: JumpLead = { commandId: 3, jumps: 2, leadMs: 0 };
  const aim = (commandId: number) =>
    JumpLead.aim(slow, { state: { ...room, commandId }, accepted: true, action: late }, 56_000);
  expect(aim(3).action).toEqual({ ...late, positionMs: 64_000 });
  expect(aim(4)).toEqual({ lead: { commandId: 4, jumps: 1, leadMs: 0 }, action: late });
});
