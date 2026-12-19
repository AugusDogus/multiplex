import { Effect, Schema as S } from "effect";
import { createRegistry, defineContract, implement } from "@multiplex/capability";
import { defaultPort, Status } from "@multiplex/emulate";
import { simulate, suite, vectors, verify } from "@multiplex/tear";
import { plexCapabilities } from "./plex";

const empty = S.Record(S.String, S.Never);
const failed = S.TaggedStruct("ChecksFailed", { failures: S.Array(S.String) });
const conformance = defineContract({
  name: "conformance.verify",
  description: "Verify every SyncPlay, election and social vector.",
  input: empty,
  output: S.Struct({ passed: S.Int, total: S.Int, failures: S.Array(S.String) }),
  error: failed,
});
const inspect = defineContract({
  name: "fixture.inspect",
  description: "List conformance fixtures or inspect one by --id.",
  input: S.Struct({ id: S.optionalKey(S.NonEmptyString) }),
  output: S.Struct({
    version: S.String,
    protocolVersion: S.String,
    ids: S.Array(S.String),
    fixture: S.optionalKey(S.Json),
  }),
  error: S.TaggedStruct("UnknownFixture", { id: S.String }),
});
const run = defineContract({
  name: "syncplay.simulate",
  description: "Replay a deterministic SyncPlay simulation with --seed (default 1).",
  input: S.Struct({
    seed: S.optionalKey(S.Int.check(S.isBetween({ minimum: 0, maximum: 4294967295 }))),
  }),
  output: S.Struct({
    seed: S.Int,
    winner: S.String,
    positionMs: S.Int,
    leader: S.String,
    electedAt: S.Int,
    failures: S.Array(S.String),
  }),
  error: failed,
});
const status = defineContract({
  name: "emulate.status",
  description: "Query the local emulator for connected clients, rooms and faults.",
  input: empty,
  output: Status,
  error: S.TaggedStruct("StatusUnavailable", { message: S.String }),
});

export function capabilities(port = defaultPort) {
  return createRegistry([
    implement(
      status,
      Effect.fn("emulate.readStatus")(function* () {
        const response = yield* Effect.tryPromise({
          try: (signal) =>
            fetch(`http://127.0.0.1:${port}/emulate/status`, {
              signal: AbortSignal.any([signal, AbortSignal.timeout(3000)]),
              redirect: "error",
            }),
          catch: () =>
            statusError(`Cannot reach port ${port}. Start the emulator with bun run emulate.`),
        });
        if (!response.ok)
          return yield* Effect.fail(statusError(`Emulator returned HTTP ${response.status}.`));
        const body = yield* Effect.tryPromise({
          try: () => response.text(),
          catch: () => statusError("Cannot read emulator response."),
        });
        return yield* S.decodeUnknownEffect(S.fromJsonString(Status))(body).pipe(
          Effect.mapError(() => statusError("Invalid emulator status response.")),
        );
      }),
    ),
    implement(conformance, () => checked(verify())),
    implement(inspect, ({ id }) => {
      const fixture = vectors.find((v) => v.id === id);
      if (id !== undefined && !fixture) return Effect.fail({ _tag: "UnknownFixture" as const, id });
      return Effect.succeed({
        version: suite.version,
        protocolVersion: suite.protocolVersion,
        ids: vectors.map((v) => v.id),
        ...(fixture ? { fixture } : {}),
      });
    }),
    implement(run, ({ seed }) => checked(simulate(seed ?? 1, suite))),
    ...plexCapabilities,
  ]);
}

function statusError(message: string) {
  return { _tag: "StatusUnavailable", message } as const;
}
function checked<T extends { failures: string[] }>(report: T) {
  return report.failures.length
    ? Effect.fail(failed.make({ failures: report.failures }))
    : Effect.succeed(report);
}
