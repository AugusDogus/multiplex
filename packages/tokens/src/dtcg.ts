/**
 * Generic DTCG (Design Tokens Community Group, 2025.10) reader: flattens groups into
 * dot-path tokens, inherits `$type` from ancestor groups, and resolves `{alias}` references.
 * Multiplex-specific structure and invariants live in `schema.ts`.
 */
import { Result } from "./result.ts";

const TOKEN_TYPES = [
  "color",
  "dimension",
  "number",
  "duration",
  "cubicBezier",
  "fontFamily",
  "fontWeight",
  // Multiplex extension; not part of DTCG 2025.10.
  "boolean",
] as const;

export type TokenType = (typeof TOKEN_TYPES)[number];

export type Token = {
  readonly path: string;
  readonly type: TokenType;
  /** Raw `$value` after alias resolution. Decoded by type-specific readers in `schema.ts`. */
  readonly value: unknown;
};

export type DtcgError = {
  readonly kind: "DtcgError";
  /** Dot path of the offending token or group (`<root>` for the document itself). */
  readonly path: string;
  readonly message: string;
};

export const isRecord = (value: unknown): value is Readonly<Record<string, unknown>> =>
  typeof value === "object" && value !== null && !Array.isArray(value);

const isTokenType = (value: unknown): value is TokenType =>
  typeof value === "string" && TOKEN_TYPES.some((t) => t === value);

const ALIAS = /^\{([^{}$][^{}]*)\}$/;
const GROUP_META = new Set(["$type", "$description", "$schema", "$extensions", "$deprecated"]);
const TOKEN_META = new Set(["$value", "$type", "$description", "$extensions", "$deprecated"]);

const err = (path: string, message: string): DtcgError => ({ kind: "DtcgError", path, message });

type Unresolved = {
  readonly path: string;
  readonly type: TokenType | undefined;
  readonly value: unknown;
};

const collect = (
  node: Readonly<Record<string, unknown>>,
  path: string,
  inherited: TokenType | undefined,
  out: Map<string, Unresolved>,
  errors: DtcgError[],
): void => {
  const where = path === "" ? "<root>" : path;
  const declared = node["$type"];
  if (declared !== undefined && !isTokenType(declared)) {
    errors.push(
      err(
        where,
        `unsupported $type ${JSON.stringify(declared)}; expected one of ${TOKEN_TYPES.join(", ")}`,
      ),
    );
  }
  const type = isTokenType(declared) ? declared : inherited;

  if ("$value" in node) {
    for (const key of Object.keys(node)) {
      if (!TOKEN_META.has(key)) errors.push(err(where, `token has unexpected property "${key}"`));
    }
    out.set(path, { path, type, value: node["$value"] });
    return;
  }

  for (const [key, child] of Object.entries(node)) {
    if (key.startsWith("$")) {
      if (!GROUP_META.has(key)) errors.push(err(where, `group has unknown property "${key}"`));
      continue;
    }
    const childPath = path === "" ? key : `${path}.${key}`;
    if (key.includes(".") || key.includes("{") || key.includes("}")) {
      errors.push(err(childPath, `name "${key}" must not contain ".", "{" or "}"`));
      continue;
    }
    if (!isRecord(child)) {
      errors.push(err(childPath, "expected a token (object with $value) or a group (object)"));
      continue;
    }
    collect(child, childPath, type, out, errors);
  }
};

const resolve = (
  token: Unresolved,
  all: ReadonlyMap<string, Unresolved>,
  seen: ReadonlyArray<string>,
): Result<Unresolved, DtcgError> => {
  if (typeof token.value !== "string") return Result.ok(token);
  const match = ALIAS.exec(token.value);
  if (match === null) return Result.ok(token);
  const target = match[1] ?? "";
  if (seen.includes(target)) {
    return Result.err(err(seen[0] ?? token.path, `alias cycle: ${[...seen, target].join(" -> ")}`));
  }
  const referenced = all.get(target);
  if (referenced === undefined) {
    return Result.err(err(token.path, `alias {${target}} does not reference a token`));
  }
  const resolved = resolve(referenced, all, [...seen, target]);
  if (!resolved.ok) return resolved;
  const type = token.type ?? resolved.value.type;
  if (
    token.type !== undefined &&
    resolved.value.type !== undefined &&
    token.type !== resolved.value.type
  ) {
    return Result.err(
      err(
        token.path,
        `alias {${target}} has $type ${resolved.value.type} but this token declares ${token.type}`,
      ),
    );
  }
  return Result.ok({ path: token.path, type, value: resolved.value.value });
};

/** Flatten a parsed DTCG document into resolved tokens keyed by dot path. Collects every error. */
const flatten = (
  document: unknown,
): Result<ReadonlyMap<string, Token>, ReadonlyArray<DtcgError>> => {
  if (!isRecord(document))
    return Result.err([err("<root>", "token document must be a JSON object")]);
  const errors: DtcgError[] = [];
  const unresolved = new Map<string, Unresolved>();
  collect(document, "", undefined, unresolved, errors);

  const tokens = new Map<string, Token>();
  for (const token of unresolved.values()) {
    const resolved = resolve(token, unresolved, [token.path]);
    if (!resolved.ok) {
      errors.push(resolved.error);
      continue;
    }
    const { type, value } = resolved.value;
    if (type === undefined) {
      errors.push(err(token.path, "token has no $type (set it on the token or an ancestor group)"));
      continue;
    }
    tokens.set(token.path, { path: token.path, type, value });
  }
  return errors.length > 0 ? Result.err(errors) : Result.ok(tokens);
};

export const Dtcg = { flatten } as const;
