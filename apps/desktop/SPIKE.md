# Multiplex desktop

Run `cargo run -p mpx-desktop` and enter the displayed PIN at `https://plex.tv/link`. If the code expires, press Enter or choose Request new PIN. The desktop saves verified PIN logins in `$XDG_CONFIG_HOME/multiplex/session.json` or `$HOME/.config/multiplex/session.json` with Unix mode `0600`. Live and individual emulator origins have separate entries. `MPX_PLEX_TOKEN` overrides the live login for one process. The server pill lists identity-verified servers and offers Plex Home profile switching, including PIN-protected accounts, and Sign Out for the current environment.

For a local session, start `bun run emulate` and run the following command in another terminal.

```sh
cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32401
```

The emulator approves its own PIN. Only an explicit loopback emulator origin allows HTTP and plain WebSockets. Discovery probes `/identity` without credentials before sending the server token.

## Controls

- Click a tab or use 1 through 5. Up and Down change libraries. Left and Right browse items.
- Press / to search. Enter submits a query or selects an item. Choose a show, season and episode in the picker. Escape closes an overlay or stops playback.
- Select Play or Resume to start a title. The desktop reports progress to Plex and shows Continue Watching when available.
- Space pauses or resumes. Left and Right seek by 15 seconds during playback. For movies and episodes, A or S opens audio and subtitle settings. Streaming also offers quality controls. F toggles fullscreen. Controls hide after 3.5 seconds of playback. Move the pointer or press a key to bring them back.
- R toggles Watch Together. Open Rooms to browse invitations. Click a room or use Up, Down and Enter to join. J accepts a room ID. Live Plex requires an invited seat. Launch with `--room-url multiplex://room/ROOM_ID` to join after sign-in.
- N creates a room for a movie or episode. Press I or choose Invite friends, select one or more Plex friends and choose Send invites. The host can also invite friends from an active room.
- SyncPlay reports readiness automatically as the player buffers. The host can start playback once all invited seats are present and ready. L leaves the room. When the host leaves on live Plex, the room closes for everyone.

A worker handles Plex REST, SyncPlay 1.6.4 and player commands. The account token is separate from the server token. The shared Rust machines arbitrate playback commands, and track lobby presence. The emulator registers joins and leaves over REST. Live Plex uses the invited seat's WebSocket connection.

## Video output

Build with the GStreamer 1.18 or newer development packages for core, app and video. Install the playback, HTTP, HLS, subtitle, audio output and codec plugins for your media, including GStreamer libav for FFmpeg codecs. GStreamer plays direct parts and HLS with synchronized audio. Rune receives NV12 or 10-bit P010 video with color metadata and supports BGRA fallback. Original asks Plex to remux failed direct video into HLS where possible. Direct Play uses GStreamer for embedded text. PMS burns bitmap subtitles and embedded HLS subtitles into the video. Multiplex renders external SRT, WebVTT, ASS and SSA text locally. Selecting 1080p, 720p or 480p requests a server transcode capped at 12, 4 or 1.5 Mbps. Select embedded audio, embedded subtitles or Plex subtitle sidecars in Playback. The solo speed menu offers 0.5× to 2×. Live TV requires a playable stream from the server.

For a separate mpv window, install `mpv` on PATH and set `MPX_EXTERNAL_MPV=1`. Signed URLs travel over private JSON IPC. The GStreamer libraries remain a build dependency.

The player marks movies and episodes watched at 90%. Skip Intro and Skip Credits follow server markers. Solo episodes offer Play Now or Dismiss during the Up Next countdown.

## Offline video

Choose Download on a movie or episode with a direct Plex library part. The app streams the file to a private temporary file and checks its length before publishing under `~/.local/share/multiplex/downloads/`. HLS playlists cannot be saved. Open Downloads from Home or press D to check progress, cancel a transfer, play or delete saved videos. The panel remains available when Plex cannot connect. It shows the last signed-in profile and server. Playback verifies the file digest and saves progress locally. Multiplex syncs progress and watched status when the server reconnects. You can also open a verified file with `--offline <path>`. Open Playback to switch embedded audio or subtitles while offline.

## Local automation

Pass `--mcp-port 8765` or set `MPX_DESKTOP_MCP_PORT=8765` to enable stateless MCP over HTTP at `http://127.0.0.1:8765/mcp`. Local processes can read the current selection and control playback without authentication. Leave it disabled on shared machines. Snapshot commands ignore this option.

Use `tools/list` for parameter schemas. The endpoint also accepts direct JSON-RPC methods `get_state`, `search`, `select_item`, `play`, `pause`, `seek`, `set_speed` (numeric `speed`), `switch_server` and `toggle_room`. Commands acknowledge queueing. Read `get_state` for the resulting selection, current search results and playback telemetry.

## Verification

```sh
cargo test -p mpx-desktop
cargo run -p mpx-desktop -- --snap multiplex.png --tree tree.json --scene room --settle
```

The video test uses FFmpeg with libx264 to generate a temporary clip. `--snap` uses deterministic mock frames. The available scenes are `home`, `room` and `player`. Add `--emulator http://127.0.0.1:32401` to hydrate the catalog before capture. The default integration test serves HTTP and WebSocket fixtures on an ephemeral loopback port, signs in two accounts, synchronizes them and verifies a Rune GPU PNG and accessibility tree.

Use `--snap-player` to capture a real decoded frame with the Rune player controls, without writing playback progress. For live PMS, supply `MPX_PLEX_TOKEN` instead of the emulator option. Omit the rating key to use the first available video. Use `--seek-secs 579 --select-subtitle 0` to seek to 579 seconds and wait for GStreamer to decode a cue from the first embedded text track. Track indices start at zero. If no cue arrives within the 20-second capture window, capture fails without writing a PNG. For a placement check with synthetic text, use `--subtitle-text "Sample caption"` instead.

```sh
cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32401 --snap-player intro.png --rating-key 204 --position-ms 6000
cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32401 --snap-player credits.png --rating-key 204 --position-ms 102000
```

Run these additional checks against a running local emulator. The second command requires mpv and uses null audio and video outputs.

```sh
MPX_TEST_EMULATOR=http://127.0.0.1:32401 cargo test -p mpx-desktop --test live_emulator -- --include-ignored
MPX_TEST_MPV_EMULATOR=http://127.0.0.1:32401 cargo test -p mpx-desktop --lib mpv_ipc_playback -- --ignored
```
