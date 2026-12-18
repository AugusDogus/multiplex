import { createInterface } from "node:readline";
import { Result, Schema as S } from "effect";
import { dispatch, type Registry } from "./registry";

const parse = S.decodeUnknownResult(S.fromJsonString(S.Json));
const request = S.decodeUnknownResult(
  S.Struct({
    jsonrpc: S.Literal("2.0"),
    id: S.optionalKey(S.Union([S.String, S.Number, S.Null])),
    method: S.String,
    params: S.optionalKey(S.Json),
  }),
);
const call = S.decodeUnknownResult(
  S.Struct({ name: S.String, arguments: S.optionalKey(S.Record(S.String, S.Json)) }),
);

const failure = (id: string | number | null, code: number, message: string) => ({
  jsonrpc: "2.0",
  id,
  error: { code, message },
});
export function toMcpServer(registry: Registry) {
  async function handle(raw: unknown) {
    const frame = request(raw);
    if (Result.isFailure(frame)) return failure(null, -32600, "Invalid Request");
    const { id, method, params } = frame.success;
    if (id === undefined) return;
    const reply = (result: unknown) => ({ jsonrpc: "2.0", id, result });
    switch (method) {
      case "initialize":
        return reply({
          protocolVersion: "2025-06-18",
          capabilities: { tools: {} },
          serverInfo: { name: "multiplex", version: "2.0.0" },
        });
      case "ping":
        return reply({});
      case "tools/list":
        return reply({
          tools: registry.capabilities.map(({ name, description, inputSchema }) => ({
            name,
            description,
            inputSchema,
          })),
        });
      case "tools/call": {
        const tool = call(params);
        if (Result.isFailure(tool))
          return failure(id, -32602, "Expected name and optional arguments object");
        const result = await dispatch(registry, tool.success.name, tool.success.arguments ?? {});
        if (Result.isFailure(result) && result.failure.kind === "NotFound")
          return failure(id, -32602, result.failure.message);
        const value = Result.isFailure(result) ? result.failure : result.success;
        return reply({
          isError: Result.isFailure(result),
          content: [{ type: "text", text: JSON.stringify(value) }],
        });
      }
      default:
        return failure(id, -32601, "Method not found");
    }
  }
  async function stdio() {
    for await (const line of createInterface({ input: process.stdin, crlfDelay: Infinity })) {
      const parsed = parse(line);
      const response = Result.isSuccess(parsed)
        ? await handle(parsed.success)
        : failure(null, -32700, "Parse error");
      if (response) process.stdout.write(JSON.stringify(response) + "\n");
    }
  }
  return { handle, stdio };
}
