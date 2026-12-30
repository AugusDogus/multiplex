import { Effect, Result, Schema as S, SchemaGetter, SchemaIssue } from "effect";

type Path = readonly PropertyKey[];

/** Where an answer is not what the schema says. */
function oddPlaces(issue: SchemaIssue.Issue, path: Path = []): readonly Path[] {
  if (issue instanceof SchemaIssue.Pointer) return oddPlaces(issue.issue, [...path, ...issue.path]);
  if (issue instanceof SchemaIssue.Composite)
    return issue.issues.flatMap((inner) => oddPlaces(inner, path));
  if (issue instanceof SchemaIssue.Filter || issue instanceof SchemaIssue.Encoding)
    return oddPlaces(issue.issue, path);
  // Of the shapes it could have been, the usual one is the first.
  const [usual] = issue instanceof SchemaIssue.AnyOf ? issue.issues : [];
  return usual === undefined ? [path] : oddPlaces(usual, path);
}

const entriesOf = (value: unknown): readonly (readonly [string, unknown])[] =>
  typeof value === "object" && value !== null ? Object.entries(value) : [];

/** The part of `path` that `raw` has: something needed that is missing leads to what needs it. */
function present(raw: unknown, path: Path): Path {
  const found: PropertyKey[] = [];
  let value = raw;
  for (const step of path) {
    const entry = entriesOf(value).find(([name]) => name === String(step));
    if (entry === undefined) break;
    found.push(step);
    value = entry[1];
  }
  return found;
}

/** `value` without what is at `paths`, none of which is empty. */
function without(value: unknown, paths: readonly Path[]): unknown {
  const kept = entriesOf(value).flatMap(([name, inner]): [string, unknown][] => {
    const within = paths.filter(([step]) => String(step) === name).map((path) => path.slice(1));
    if (within.some((path) => path.length === 0)) return [];
    return [[name, within.length === 0 ? inner : without(inner, within)]];
  });
  return Array.isArray(value) ? kept.map(([, inner]) => inner) : Object.fromEntries(kept);
}

type Decode<A> = (raw: unknown) => Result.Result<A, S.SchemaError>;

/**
 * Reads what Plex sends when a part of it is odd. A detail that makes no sense is dropped, or else
 * the smallest thing around it that can go: a cast member without a name, not the film. Only what
 * lacks something it cannot do without, such as a title's name, does not decode.
 */
export const Lenient = {
  /** The plain way first, so that only what is odd takes longer. */
  decoder: <A>(schema: S.Decoder<A>): Decode<A> => {
    const plainly = S.decodeUnknownResult(schema);
    const naming = S.decodeUnknownResult(schema, { errors: "all" });
    return (raw) => {
      const whole = plainly(raw);
      if (Result.isSuccess(whole)) return whole;
      let rest = raw;
      for (;;) {
        const decoded = naming(rest);
        if (Result.isSuccess(decoded)) return decoded;
        const odd = oddPlaces(decoded.failure.issue).map((path) => present(rest, path));
        if (odd.some((path) => path.length === 0)) return decoded;
        rest = without(rest, odd);
      }
    };
  },

  /** The entries of a list that decode; an odd one never hides the rest. */
  each: <A>(decode: Decode<A>, entries: readonly unknown[] = []): readonly A[] =>
    entries.flatMap((entry) => {
      const decoded = decode(entry);
      return Result.isSuccess(decoded) ? [decoded.success] : [];
    }),

  /** For the one thing an answer is about: without it, the answer cannot be read. */
  schema: <A>(schema: S.Codec<A, unknown>) => {
    const decode = Lenient.decoder(schema);
    return S.Unknown.pipe(
      S.decodeTo(S.toType(schema), {
        decode: SchemaGetter.transformEffect((raw: unknown) =>
          Effect.fromResult(Result.mapError(decode(raw), (error) => error.issue)),
        ),
        encode: SchemaGetter.passthroughSubtype(),
      }),
    );
  },

  /** For a list that is there for its first entry: it cannot be read if every entry is odd. */
  some: <A>(schema: S.Codec<A, unknown>) => {
    const decode = Lenient.decoder(schema);
    return S.Array(S.Unknown).pipe(
      S.decodeTo(S.Array(S.toType(schema)), {
        decode: SchemaGetter.transformEffect((raw: readonly unknown[]) => {
          const entries = raw.map(decode);
          const [odd] = entries.filter(Result.isFailure);
          const good = entries.filter(Result.isSuccess).map((entry) => entry.success);
          return good.length > 0 || odd === undefined
            ? Effect.succeed(good)
            : Effect.fail(odd.failure.issue);
        }),
        encode: SchemaGetter.passthroughSubtype(),
      }),
    );
  },
} as const;
