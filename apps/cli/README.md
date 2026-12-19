# Multiplex control plane

Run these commands from the workspace root.

```sh
bun --filter @multiplex/cli cli -- --help
bun apps/cli/src/main.ts conformance.verify --json
bun apps/cli/src/main.ts fixture.inspect --id sync-04-small-drift-soft-nudge
bun apps/cli/src/main.ts syncplay.simulate --seed 42
bun apps/cli/src/main.ts emulate.status
```

Start the emulator with `bun run emulate` on loopback port 32401 for
`emulate.status` and the following offline examples. The conformance,
fixture and simulation commands work without a server.

```sh
origin=http://127.0.0.1:32401
bun apps/cli/src/main.ts plex.homeUsers --emulatorOrigin "$origin"
bun apps/cli/src/main.ts plex.friends --emulatorOrigin "$origin"
bun apps/cli/src/main.ts plex.servers --emulatorOrigin "$origin"
bun apps/cli/src/main.ts plex.search --emulatorOrigin "$origin" --query Orbit
bun apps/cli/src/main.ts plex.timeline --emulatorOrigin "$origin" --ratingKey 203 --state paused --time 42000 --duration 120000
bun apps/cli/src/main.ts plex.continueWatching --emulatorOrigin "$origin"
bun apps/cli/src/main.ts plex.timeline --emulatorOrigin "$origin" --ratingKey 203 --action scrobble
bun apps/cli/src/main.ts plex.timeline --emulatorOrigin "$origin" --ratingKey 203 --action unscrobble
bun apps/cli/src/main.ts rooms.list --emulatorOrigin "$origin"
```

For live Plex, omit `emulatorOrigin` and supply `MPX_PLEX_TOKEN` through
the environment. The CLI checks server identities before accessing media.
Use `--machineIdentifier` to select a verified server for library or timeline
calls. The default is the first verified server. Timeline writes affect the
selected library. Times are in milliseconds. Live room listings cover the
account's rooms. Emulator listings include all active room summaries.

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
