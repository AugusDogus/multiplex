# Multiplex control plane

Run these commands from the workspace root.

```sh
bun --filter @multiplex/cli cli -- --help
bun apps/cli/src/main.ts conformance.verify --json
bun apps/cli/src/main.ts fixture.inspect --id sync-04-small-drift-soft-nudge
bun apps/cli/src/main.ts syncplay.simulate --seed 42
bun apps/cli/src/main.ts emulate.status
```

Start the emulator with `bun run emulate` on loopback port 32401. Only
`emulate.status` requires it. The other commands use local conformance data
and Tear's seeded virtual clock.

Run `bun apps/cli/src/main.ts serve-http` on loopback port 32402. Discover
contracts through `GET /capabilities` or `GET /openapi.json`. Send a JSON
object to `POST /capabilities/<name>`, using `{}` for commands without arguments.

For MCP stdio use `bun apps/cli/src/main.ts mcp` directly. Bun 1.4.4's
workspace filter prefixes stdout and does not forward piped stdin. Each
request and response occupies one line. For example, send this request
after initialization.

```json
{
  "jsonrpc": "2.0",
  "id": 1,
  "method": "tools/call",
  "params": { "name": "syncplay.simulate", "arguments": { "seed": 42 } }
}
```
