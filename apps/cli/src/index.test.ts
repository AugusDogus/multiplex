import { expect, test } from "bun:test";
import { toCli, toHttpHandler } from "@multiplex/capability";
import { startEmulator } from "@multiplex/emulate";
import { vectors } from "@multiplex/tear";
import { capabilities } from "./index";

test("the same registry inspects vectors, checks conformance, simulates and queries live status", async () => {
  const server = startEmulator(0);
  try {
    const registry = capabilities(server.port);
    const cli = toCli(registry);
    expect((await cli(["conformance.verify", "--unexpected=1"])).exitCode).toBe(1);
    expect((await cli(["fixture.inspect", "--id", vectors[0]?.id ?? ""])).stdout).toContain(
      "description",
    );
    expect((await cli(["fixture.inspect", "--id", "missing"])).exitCode).toBe(1);
    expect((await cli(["syncplay.simulate", "--seed", "-1"])).exitCode).toBe(1);
    expect((await cli(["syncplay.simulate", "--seed=42", "--json"])).stdout).toContain('"seed":42');
    expect((await cli(["emulate.status", "--json"])).stdout).toContain('"clients":0');
    const response = await toHttpHandler(registry)(
      new Request("http://localhost/capabilities/conformance.verify", {
        method: "POST",
        body: "{}",
      }),
    );
    expect(await response.json()).toEqual({
      total: vectors.length,
      passed: vectors.length,
      failures: [],
    });
  } finally {
    await server.stop();
  }
});

test("MCP stdio handles initialization, notifications, invalid JSON and a tool call", async () => {
  const child = Bun.spawn([process.execPath, import.meta.dir + "/main.ts", "mcp"], {
    stdin: "pipe",
    stdout: "pipe",
  });
  child.stdin.write(
    [
      '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}',
      '{"jsonrpc":"2.0","method":"notifications/initialized"}',
      "{",
      '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"conformance.verify"}}',
      "",
    ].join("\n"),
  );
  child.stdin.end();
  const output = await new Response(child.stdout).text();
  expect(await child.exited).toBe(0);
  const lines = output.trim().split("\n");
  expect(lines).toHaveLength(3);
  expect(lines[0]).toContain('"serverInfo"');
  expect(lines[1]).toContain('"code":-32700');
  expect(lines[2]).toContain('"isError":false');
});
