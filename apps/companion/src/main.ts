import { DispatchError, toCli, toMcpServer, type Registry } from "@multiplex/capability";
import { Config, Effect, Option, Redacted, Schema as S } from "effect";
import { makeCompanion, operatorKey, operatorPaths } from "./index";

const port = await Effect.runPromise(Config.Port("PORT").pipe(Config.withDefault(32403)));
const companion = await Effect.runPromise(makeCompanion);
const args = process.argv.slice(2);
if (args[0] === "--") args.shift();

if (!args.length) {
  const hostname = await Effect.runPromise(
    Config.String("HOST").pipe(Config.withDefault("127.0.0.1")),
  );
  const server = Bun.serve({
    development: false,
    hostname,
    port,
    maxRequestBodySize: 16 * 1024,
    fetch: companion.fetch,
  });
  console.log(`Multiplex companion listening on ${server.url}`);
} else {
  // CLI and MCP must redeem against the same live budgets as HTTP clients.
  const key = Option.getOrUndefined(await Effect.runPromise(operatorKey));
  const { capabilities } = companion.registry;
  const registry: Registry = {
    capabilities,
    invoke: Effect.fn("companion.invokeLocal")(function* (name: string, input: unknown) {
      if (!capabilities.some((c) => c.name === name))
        return yield* new DispatchError({
          kind: "NotFound",
          message: "Unknown companion capability.",
        });
      const path = "/capabilities/" + name;
      const headers = new Headers({ "content-type": "application/json" });
      if (key && operatorPaths.has(path))
        headers.set("authorization", "Bearer " + Redacted.value(key));
      const { status, body } = yield* Effect.tryPromise({
        try: async (signal) => {
          const response = await fetch(`http://127.0.0.1:${port}${path}`, {
            method: "POST",
            headers,
            body: JSON.stringify(input),
            signal: AbortSignal.any([signal, AbortSignal.timeout(5000)]),
            redirect: "error",
          });
          return { status: response.status, body: await response.text() };
        },
        catch: () =>
          new DispatchError({
            kind: "CapabilityFailed",
            message: `Cannot reach the companion. Check port ${port} and start the service.`,
          }),
      });
      const value = yield* S.decodeUnknownEffect(S.fromJsonString(S.Json))(body).pipe(
        Effect.mapError(
          () =>
            new DispatchError({
              kind: "InvalidOutput",
              message: "Expected JSON from the companion.",
            }),
        ),
      );
      if (status === 200) return value;
      return yield* new DispatchError({
        kind: status === 400 ? "InvalidInput" : "CapabilityFailed",
        message: `Companion returned HTTP ${status}.`,
        detail: value,
      });
    }),
  };
  if (args[0] === "mcp") await toMcpServer(registry).stdio();
  else {
    const { stdout, exitCode } = await toCli(registry)(args);
    console.log(stdout);
    process.exitCode = exitCode;
  }
}
