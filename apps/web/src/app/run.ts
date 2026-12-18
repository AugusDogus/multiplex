import { Effect, type Result } from "effect";

/** Bridge from Effect to React event handlers: failures arrive as values, never as rejections. */
export function runResult<A, E>(effect: Effect.Effect<A, E>): Promise<Result.Result<A, E>> {
  return Effect.runPromise(Effect.result(effect));
}

/**
 * Like `runResult`, but aborting `signal` interrupts the effect (for example a PIN poll the
 * user cancelled) and resolves `undefined` instead of a result.
 */
export function runCancellable<A, E>(
  effect: Effect.Effect<A, E>,
  signal: AbortSignal,
): Promise<Result.Result<A, E> | undefined> {
  return Effect.runPromise(Effect.result(effect), { signal }).then(
    (result) => (signal.aborted ? undefined : result),
    (cause: unknown) => {
      if (signal.aborted) return undefined;
      throw cause;
    },
  );
}

/** Every client error carries a reader-facing `message`. */
export function describe(error: { readonly message: string }) {
  return error.message;
}
