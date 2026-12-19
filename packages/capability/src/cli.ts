import { Option, Result, Schema as S } from "effect";
import { dispatch, type Registry } from "./registry";

const parse = S.decodeUnknownOption(S.fromJsonString(S.Json));
const object = S.Struct({
  properties: S.Record(S.String, S.Struct({ type: S.optionalKey(S.String) })),
});
const fields = S.decodeUnknownOption(S.Union([object, S.Struct({ anyOf: S.Array(object) })]));

function args(values: readonly string[], schema: unknown) {
  const decoded = Option.getOrUndefined(fields(schema));
  const variants = decoded === undefined ? [] : "anyOf" in decoded ? decoded.anyOf : [decoded];
  const fieldType = (key: string) => {
    const types = new Set(variants.flatMap(({ properties }) => properties[key]?.type ?? []));
    return types.size === 1 ? types.values().next().value : undefined;
  };
  const entries = new Map<string, S.Json>();
  for (let i = 0; i < values.length; i++) {
    const match = /^--([\w.-]+)(?:=(.*))?$/.exec(values[i] ?? "");
    const key = match?.[1];
    if (!key || entries.has(key)) return;
    const next = values[i + 1];
    const value =
      match?.[2] ?? (next !== undefined && !next.startsWith("--") ? values[++i] : undefined);
    if (value === undefined) {
      if (fieldType(key) !== "boolean") return;
      entries.set(key, true);
    } else {
      entries.set(
        key,
        fieldType(key) === "string" ? value : Option.getOrElse(parse(value), () => value),
      );
    }
  }
  return Object.fromEntries(entries);
}

export function toCli(registry: Registry) {
  return async (argv: readonly string[]) => {
    const json = argv.includes("--json");
    const [name, ...rest] = argv.filter((v) => v !== "--json" && v !== "--" && v !== "--help");
    const reply = (exitCode: number, value: unknown) => ({
      exitCode,
      stdout:
        typeof value === "string" && !json ? value : JSON.stringify(value, null, json ? 0 : 2),
    });
    const entry = registry.capabilities.find((c) => c.name === name);
    if (!name || argv.includes("--help")) {
      if (name && !entry) return reply(1, { message: `Unknown capability ${name}` });
      const list = entry ? [entry] : registry.capabilities;
      return reply(
        0,
        json
          ? list
          : [
              "Usage: cli <capability> [--key value] [--json]",
              ...list.map((c) => `${c.name}  ${c.description}`),
              ...(entry ? [JSON.stringify(entry.inputSchema)] : []),
            ].join("\n"),
      );
    }
    const input = args(rest, entry?.inputSchema);
    if (!input) return reply(1, { message: "Expected unique --key value arguments. See --help." });
    const result = await dispatch(registry, name, input);
    return Result.isSuccess(result) ? reply(0, result.success) : reply(1, result.failure);
  };
}
