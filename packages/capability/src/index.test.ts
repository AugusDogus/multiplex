import { expect, test } from "bun:test";
import { Effect, Schema as S } from "effect";
import {
  createRegistry,
  defineContract,
  implement,
  toCli,
  toHttpHandler,
  toMcpServer,
} from "./index";

const contract = defineContract({
  name: "scale",
  description: "Scale a quantity",
  input: S.Struct({ count: S.Int, double: S.Boolean, label: S.String }),
  output: S.Struct({ total: S.Int.check(S.isGreaterThan(0)), label: S.String }),
  error: S.Struct({ reason: S.NonEmptyString }),
});
const registry = createRegistry([
  implement(contract, ({ count, double, label }) =>
    count < 0
      ? Effect.fail({ reason: count === -1 ? "negative" : "" })
      : Effect.succeed({ total: count * (double ? 2 : 1), label }),
  ),
]);
const cli = toCli(registry);
const http = toHttpHandler(registry);
const mcp = toMcpServer(registry);
const rpc = (method: string, params = {}) => mcp.handle({ jsonrpc: "2.0", id: 1, method, params });
const post = (count: number) =>
  http(
    new Request("http://localhost/capabilities/scale", {
      method: "POST",
      body: JSON.stringify({ count, double: true, label: "001" }),
    }),
  );

test("a single schema projects typed inputs and identical wire values", async () => {
  const expected = { total: 6, label: "001" };
  expect(await cli(["scale", "--count", "3", "--double", "--label=001", "--json"])).toEqual({
    exitCode: 0,
    stdout: JSON.stringify(expected),
  });
  expect(await (await post(3)).json()).toEqual(expected);
  expect(
    await rpc("tools/call", { name: "scale", arguments: { count: 3, double: true, label: "001" } }),
  ).toMatchObject({
    result: { isError: false, content: [{ type: "text", text: JSON.stringify(expected) }] },
  });
  expect((await cli(["--help"])).stdout).toContain("scale");
  expect(await rpc("tools/list")).toMatchObject({
    result: { tools: [{ name: "scale", inputSchema: { type: "object" } }] },
  });
  expect(await (await http(new Request("http://localhost/capabilities"))).json()).toEqual(
    registry.capabilities,
  );
  expect(await (await http(new Request("http://localhost/openapi.json"))).json()).toMatchObject({
    paths: { "/capabilities/scale": { post: { operationId: "scale" } } },
  });
});
test("invalid inputs, outputs and failures are distinct from validated domain errors", async () => {
  expect((await cli(["scale", "--double", "--count", "oops"])).exitCode).toBe(1);
  expect(await rpc("tools/call", { name: "scale" })).toMatchObject({ result: { isError: true } });
  await Promise.all(
    (
      [
        [1.1, 400, "InvalidInput"],
        [0, 500, "InvalidOutput"],
        [-1, 422, "CapabilityFailed"],
        [-2, 500, "InvalidError"],
      ] as const
    ).map(async ([count, status, kind]) => {
      const response = await post(count);
      expect(response.status).toBe(status);
      expect(await response.json()).toMatchObject({ kind });
    }),
  );
  expect(await rpc("unknown")).toMatchObject({ id: 1, error: { code: -32601 } });
  expect(await mcp.handle({ jsonrpc: "2.0", method: "notifications/initialized" })).toBeUndefined();
});

test("encoded values cross the wire and implementations see decoded values", async () => {
  const increment = defineContract({
    name: "increment",
    description: "Increment a number encoded as a string",
    input: S.Struct({ value: S.NumberFromString }).annotate({ identifier: "IncrementInput" }),
    output: S.NumberFromString,
    error: S.Never,
  });
  const adapter = toCli(
    createRegistry([implement(increment, ({ value }) => Effect.succeed(value + 1))]),
  );
  expect(await adapter(["increment", "--value", "42", "--json"])).toEqual({
    exitCode: 0,
    stdout: '"43"',
  });
});

test("CLI preserves numeric strings for object union variants exposed to MCP", async () => {
  const edit = defineContract({
    name: "edit",
    description: "Edit an entry",
    input: S.Union([
      S.Struct({ id: S.String, count: S.Int }),
      S.Struct({ id: S.String, remove: S.Boolean }),
    ]),
    output: S.String,
    error: S.Never,
  });
  const edits = createRegistry([implement(edit, ({ id }) => Effect.succeed(id))]);
  expect(await toCli(edits)(["edit", "--id", "101", "--count", "42"])).toEqual({
    exitCode: 0,
    stdout: "101",
  });
  expect(await toCli(edits)(["edit", "--id", "102", "--remove"])).toEqual({
    exitCode: 0,
    stdout: "102",
  });
  expect(
    await toMcpServer(edits).handle({ jsonrpc: "2.0", id: 1, method: "tools/list" }),
  ).toMatchObject({
    result: { tools: [{ inputSchema: { type: "object", anyOf: expect.any(Array) } }] },
  });
});
