# Multiplex desktop

Run `cargo run -p mpx-desktop` and enter the displayed PIN at `https://plex.tv/link`. The desktop saves verified PIN logins in `$XDG_CONFIG_HOME/multiplex/session.json` or `$HOME/.config/multiplex/session.json` with Unix mode `0600`. Live and individual emulator origins have separate entries. `MPX_PLEX_TOKEN` overrides the live login for one process. The server pill lists identity-verified servers and includes Sign Out for the current environment.

For a local session, start `bun run emulate` and run the following command in another terminal.

```sh
cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32401
```

The emulator approves its own PIN. Only an explicit loopback emulator origin allows HTTP and plain WebSockets. Discovery probes `/identity` without credentials before sending the server token.

## Controls

- Click a tab or use 1 through 5. Up and Down change libraries. Left and Right browse items.
- Press / to search. Enter submits a query or selects an item. Choose a show, season and episode in the picker. Escape closes an overlay or stops playback.
- Select Play or Resume to start a title. The desktop reports progress to Plex and shows Continue Watching when available.
- Space pauses or resumes. Left and Right seek by 15 seconds during playback. A or S opens audio, subtitle and quality settings. P hides or shows the controls.
- R toggles Watch Together. N creates a room for the selection. Use I to create one with a Plex user ID invited. J accepts a room ID. Press Enter to join. Live Plex requires an invited seat. L leaves.
- C starts a chat message. Enter sends it and Escape cancels. F sends applause. Click a seat to send a heart.

A worker handles Plex REST, SyncPlay 1.6.4 and player commands. The account token is separate from the server token. The shared Rust machines arbitrate playback commands, track lobby presence and bound social history. The emulator registers joins and leaves over REST. Live Plex uses the invited seat's WebSocket connection.

## Video output

Build with the GStreamer 1.0 development packages for core, app and video. Install the playback, HTTP, HLS, subtitle, audio output and codec plugins for your media, including GStreamer libav for FFmpeg codecs. GStreamer plays direct parts and HLS with synchronized audio. The app sink uploads BGRA frames into Rune's native surface. Quality limits the displayed resolution locally, with a default of 720p. Track selection targets embedded streams. Live TV requires a playable stream from the server.

For a separate mpv window, install `mpv` on PATH and set `MPX_EXTERNAL_MPV=1`. Signed URLs travel over private JSON IPC. The GStreamer libraries remain a build dependency.

## Local automation

Pass `--mcp-port 8765` or set `MPX_DESKTOP_MCP_PORT=8765` to enable stateless MCP over HTTP at `http://127.0.0.1:8765/mcp`. Local processes can read the current selection and control playback without authentication. Leave it disabled on shared machines. Snapshot commands ignore this option.

Use `tools/list` for parameter schemas. The endpoint also accepts direct JSON-RPC methods `get_state`, `search`, `select_item`, `play`, `pause`, `seek`, `switch_server` and `toggle_room`. Commands acknowledge queueing. Read `get_state` for the resulting selection, current search results and playback telemetry.

## Verification

```sh
cargo test -p mpx-desktop
cargo run -p mpx-desktop -- --snap multiplex.png --tree tree.json --scene room --settle
```

The video test uses FFmpeg with libx264 to generate a temporary clip. Snapshots use deterministic mock frames. The available scenes are `home`, `room` and `player`. Add `--emulator http://127.0.0.1:32401` to hydrate the catalog before capture. The default integration test serves HTTP and WebSocket fixtures on an ephemeral loopback port, signs in two accounts, synchronizes them and verifies a Rune GPU PNG and accessibility tree.

Run these additional checks against a running local emulator. The second command requires mpv and uses null audio and video outputs.

```sh
MPX_TEST_EMULATOR=http://127.0.0.1:32401 cargo test -p mpx-desktop --test live_emulator -- --include-ignored
MPX_TEST_MPV_EMULATOR=http://127.0.0.1:32401 cargo test -p mpx-desktop --lib mpv_ipc_playback -- --ignored
```
