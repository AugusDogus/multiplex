import { Effect, Result, Schema as S } from "effect";

type Contract<I, O, E> = {
  name: string;
  description: string;
  input: S.Codec<I, unknown>;
  output: S.Codec<O, unknown>;
  error: S.Codec<E, unknown>;
};

export function defineContract<I, O, E>(contract: Contract<I, O, E>) {
  return contract;
}

export class DispatchError extends S.TaggedError<DispatchError>()("DispatchError", {
  kind: S.Literals([
    "NotFound",
    "InvalidInput",
    "InvalidOutput",
    "InvalidError",
    "CapabilityFailed",
  ]),
  message: S.String,
  detail: S.optionalKey(S.Json),
}) {}

const strict = { onExcessProperty: "error" } as const;

// MCP requires an explicit object type even when the input schema is a union.
const objectUnion = S.is(S.Struct({ anyOf: S.Array(S.Struct({ type: S.Literal("object") })) }));

function document(schema: S.Top) {
  const { schema: root, definitions } = S.toJsonSchemaDocument(schema, {
    ...strict,
    referencePolicy: () => undefined,
  });
  return { ...root, ...(objectUnion(root) ? { type: "object" } : {}), $defs: definitions };
}

// Close over each handler's concrete types before putting it in a heterogeneous registry.
export function implement<I, O, E>(
  contract: Contract<I, O, E>,
  handler: (input: I) => Effect.Effect<O, E>,
) {
  const { name, description, input, output, error } = contract;
  const decode = S.decodeUnknownEffect(S.toCodecJson(input), strict);
  const encode = S.encodeEffect(S.toCodecJson(output), strict);
  const encodeError = S.encodeEffect(S.toCodecJson(error), strict);
  const invoke = Effect.fn(name)(function* (raw: unknown) {
    const value = yield* decode(raw).pipe(
      Effect.mapError((e) => new DispatchError({ kind: "InvalidInput", message: e.message })),
    );
    const result = yield* Effect.result(handler(value));
    if (Result.isFailure(result)) {
      const detail = yield* encodeError(result.failure).pipe(
        Effect.mapError((e) => new DispatchError({ kind: "InvalidError", message: e.message })),
      );
      return yield* new DispatchError({
        kind: "CapabilityFailed",
        message: `${name} failed`,
        detail,
      });
    }
    return yield* encode(result.success).pipe(
      Effect.mapError((e) => new DispatchError({ kind: "InvalidOutput", message: e.message })),
    );
  });
  return {
    description: {
      name,
      description,
      inputSchema: document(input),
      outputSchema: document(output),
      errorSchema: document(error),
    },
    invoke,
  };
}

export function createRegistry(entries: readonly ReturnType<typeof implement>[]) {
  const byName = new Map(entries.map((entry) => [entry.description.name, entry]));
  if (byName.size !== entries.length) throw new TypeError("Duplicate capability name in registry");
  const capabilities = entries.map((entry) => entry.description);
  function invoke(name: string, input: unknown) {
    const entry = byName.get(name);
    return entry
      ? entry.invoke(input)
      : Effect.fail(
          new DispatchError({
            kind: "NotFound",
            message: `Unknown capability ${name}. See --help.`,
          }),
        );
  }
  return { capabilities, invoke };
}
export type Registry = ReturnType<typeof createRegistry>;

export function dispatch(registry: Registry, name: string, input: unknown) {
  return Effect.runPromise(Effect.result(registry.invoke(name, input)));
}
