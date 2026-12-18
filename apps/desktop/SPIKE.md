# Multiplex desktop

Run `cargo run -p mpx-desktop` and enter the displayed PIN at `https://plex.tv/link`. Each launch creates a fresh session. Credentials remain in memory. The app uses the first server whose identity matches Plex discovery over HTTPS.

For a local session, start `bun run emulate` and run the following command in another terminal.

```sh
cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32401
```

The emulator approves its own PIN. Only an explicit loopback emulator origin allows HTTP and plain WebSockets. Discovery probes `/identity` without credentials before sending the server token.

## Controls

- Click a tab or use 1 through 5. Up and Down change libraries. Left and Right browse items.
- Enter opens details. Enter again starts playback. Escape backs out.
- Space pauses or resumes. Left and Right in details seek by 15 seconds. A and S cycle audio and subtitles.
- R toggles Watch Together. N creates a room for the selection. Use I to create one with a Plex user ID invited. J accepts a room ID. Press Enter to join. Live Plex requires an invited seat. L leaves.
- C starts a chat message. Enter sends it and Escape cancels. F sends applause. Click a seat to send a heart.

A worker handles Plex REST, SyncPlay 1.6.4 and mpv JSON IPC. The account token is separate from the server token. The shared Rust machines arbitrate playback commands, track lobby presence and bound social history. The emulator registers joins and leaves over REST. Live Plex uses the invited seat's WebSocket connection.

## Video output

Install `mpv` on PATH for interactive playback. mpv renders in its own window with automatic hardware decoding. A private Unix socket or Windows named pipe carries JSON commands and replies. Signed playback URLs travel over IPC and stay out of process arguments and UI telemetry. The player accepts direct parts and HLS playlists. Live TV playback needs a stream part from the server. The app does not allocate a physical DVR tuner.

`MpvPlaybackBackend::planned_interop` documents the future in-process libmpv texture layouts. Linux uses NV12 DMA-BUF planes, macOS uses VideoToolbox IOSurface and Windows uses D3D11 shared textures. IPC does not export textures into Rune. The compatibility feature `mpv` requires no native linking.

## Verification

```sh
cargo test -p mpx-desktop
cargo run -p mpx-desktop -- --snap multiplex.png --tree tree.json --scene room --settle
```

Snapshots use deterministic mock frames. The available scenes are `home`, `room` and `player`. Add `--emulator http://127.0.0.1:32401` to hydrate the catalog before capture. The default integration test serves HTTP and WebSocket fixtures on an ephemeral loopback port, signs in two accounts, synchronizes them and verifies a Rune GPU PNG and accessibility tree.

Run these additional checks against a running local emulator. The second command requires mpv and uses null audio and video outputs.

```sh
MPX_TEST_EMULATOR=http://127.0.0.1:32401 cargo test -p mpx-desktop --test live_emulator -- --include-ignored
MPX_TEST_MPV_EMULATOR=http://127.0.0.1:32401 cargo test -p mpx-desktop --lib mpv_ipc_playback -- --ignored
```
