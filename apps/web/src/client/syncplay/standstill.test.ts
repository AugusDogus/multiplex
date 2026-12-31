import { expect, test } from "bun:test";
import { Schema as S } from "effect";
import raw from "../../../../../spec/conformance/standstill.vectors.json";
import { Arbiter, type ArbiterState } from "./arbiter";
import { Standstill } from "./standstill";

const nowMs = S.Finite;
const Vectors = S.Struct({
  times: S.Struct({ standsMs: S.Finite, movedMs: S.Finite }),
  standstillVectors: S.NonEmptyArray(
    S.Struct({
      id: S.String,
      steps: S.NonEmptyArray(
        S.Union([
          S.Struct({
            kind: S.Literal("room"),
            nowMs,
            paused: S.Boolean,
            positionMs: S.Finite,
          }),
          S.Struct({
            kind: S.Literal("seats"),
            nowMs,
            ready: S.Record(S.String, S.NullOr(S.Boolean)),
          }),
          S.Struct({
            kind: S.Literal("back"),
            nowMs,
            goesBackToMs: S.NullOr(S.Finite),
          }),
        ]),
      ),
    }),
  ),
});
const { times, standstillVectors } = S.decodeUnknownSync(Vectors)(raw);

test("the times are the shared ones", () => {
  expect(times).toEqual({ standsMs: Standstill.standsMs, movedMs: Standstill.movedMs });
});

for (const { id, steps } of standstillVectors)
  test(id, () => {
    let state: ArbiterState = Arbiter.initial("alice", 0);
    let ready: readonly (boolean | null)[] = [];
    let now: Standstill = Standstill.someone;
    for (const step of steps) {
      if (step.kind === "back") {
        expect(Standstill.goesBackTo(now, step.nowMs) ?? null).toBe(step.goesBackToMs);
        continue;
      }
      if (step.kind === "room") {
        const { paused, positionMs } = step;
        state = { ...state, paused, positionMs, lastUpdateMs: step.nowMs };
      } else ready = Object.values(step.ready);
      now = Standstill.next(now, ready, state, step.nowMs);
    }
  });
