# Multiplex desktop

Run `cargo run -p mpx-desktop`. Until you sign in, the window shows only a sign-in card. Choose Sign in with Plex, or press Enter, and Plex's own sign-in page opens in your browser. There is no code to copy or type: once you are done there, Plex sends the browser to a page that Multiplex serves on `127.0.0.1` while it waits, which says that the tab can be closed, and the window comes back signed in. That page carries no token or code. Without it, or in another browser, Multiplex asks Plex every two seconds and signs in all the same. Open Plex sign-in opens the page again, Copy Link is there for when no browser opens, and Cancel makes the page that was opened useless. A sign-in that expires while it waits offers Try Again. The desktop saves verified logins in `$XDG_CONFIG_HOME/multiplex/session.json` or `$HOME/.config/multiplex/session.json` with Unix mode `0600`. Live and individual emulator origins have separate entries. `MPX_PLEX_TOKEN` overrides the live login for one process. The account row in the sidebar opens the account menu: Plex Pass status, Plex Home profiles (with a PIN for protected ones), Settings and Sign Out. More in the sidebar lists every identity-verified server and its libraries. Pages that were opened and their pictures are kept under `$XDG_CACHE_HOME/multiplex/` or `~/.cache/multiplex/`, in a folder for each profile and server that only this user can read, without any token. What was unused for longest goes once all of it passes 300 MB, and signing out removes everything. Color scheme, themes, playback settings and subtitle size are kept in `preferences.json` beside the session, as are the last 500 videos whose tracks were picked in the player.

For a local session, start `bun run emulate` and run the following command in another terminal.

```sh
cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32401
```

The emulator approves its own PIN. Only an explicit loopback emulator origin allows HTTP and plain WebSockets. Discovery probes `/identity` without credentials before sending the server token.

## Controls

- Home lists Watch Together rooms, Continue Watching, the Watchlist, then the server's own rows. A row's title opens everything in it.
- Pick a library in the sidebar or use 1 through 5. The header switches it between Recommended, Library, Collections, Playlists and Categories. Library has the server's own types, filters and sorts. Choosing the active sort flips it. Arrow keys move through tiles and Enter opens one.
- A playlist of films or episodes is a list. Drag a row by its handle to move it, or focus the handle and press Up or Down. The cross takes it out of the playlist. A smart playlist has neither.
- Hover a library in the sidebar and choose its menu to pin or unpin it.
- Press / or Ctrl+K to search every connected server or run an action such as Appearance settings.
- A title's page has Play or Resume, a watched toggle, Share and a More menu. Cards open the same menu from their button or a right click. Play Next and Add to Queue show while something of the same kind is playing outside a room: minimize the player to find more. The queue button beside the volume lists what follows, whatever Auto Play says. Get Info lists the file and its streams, and View XML opens the raw item in your browser from a private temporary file, so no token ends up in an address.
- Space pauses or resumes. Left and Right seek by 10 seconds during playback. Hold the video to play at double speed. For movies and episodes, A or S opens settings: quality, speed, audio, subtitles and Auto Play. F toggles fullscreen. Controls hide after 3.5 seconds of playback. Move the pointer or press a key to bring them back.
- R opens Watch Together, with rooms to join. J accepts a room link or ID. Live Plex requires an invited seat. Launch with `--room-url multiplex://room/ROOM_ID` to join after sign-in.
- Watch Together in a title's More menu picks friends and creates the room. N creates one without inviting anyone. The lobby lists everyone invited. The host can press I to invite more people, which Plex allows nobody else.
- Anyone in the lobby can press Start, or Space or Enter, as soon as the room is connected. It waits for nobody, and everybody in the lobby goes to the player. SyncPlay reports readiness automatically as the player buffers. Leaving the lobby page or closing the player keeps the room open, with a bar under the library that leads back. Leave or L leaves it, and takes only you out of the room: the others keep it, and it ends with the last of them. Quitting the app keeps your seat, so the room stays in your list until you leave it there.
- When an episode ends in a room, everybody goes on to the next one together, in a room of its own. Up Next shows from the credits on and counts down over the last five seconds, and Play Now takes along whoever is offered it with Auto Play on. Dismiss, or closing the player, stays behind; the lobby then offers Follow.
- Escape closes a menu, a dialog, a page or the player.

A worker handles Plex REST, SyncPlay 1.6.4 and player commands. The account token is separate from the server token. The shared Rust machines arbitrate playback commands, and track lobby presence. The emulator registers joins and leaves over REST. Live Plex uses the invited seat's WebSocket connection.

## Video output

Build with the GStreamer 1.18 or newer development packages for core, app and video. Install the playback, HTTP, HLS, subtitle, audio output and codec plugins for your media, including GStreamer libav for FFmpeg codecs. GStreamer plays direct parts and HLS with synchronized audio. Rune receives NV12 or 10-bit P010 video with color metadata and supports BGRA fallback. Original asks Plex to remux failed direct video into HLS where possible. Direct Play uses GStreamer for embedded text. PMS burns bitmap subtitles and embedded HLS subtitles into the video. Multiplex renders external SRT, WebVTT, ASS and SSA text locally. Selecting 1080p, 720p or 480p requests a server transcode capped at 12, 4 or 1.5 Mbps. Select embedded audio, embedded subtitles or Plex subtitle sidecars in the player's settings. Outside a room, speed goes from 0.5× to 2×. Live TV requires a playable stream from the server.

For a separate mpv window, install `mpv` on PATH and set `MPX_EXTERNAL_MPV=1`. Signed URLs travel over private JSON IPC. The GStreamer libraries remain a build dependency.

When its stream is lost, a title stays in the player with the reason, and goes on by itself from the same place once the server answers, for up to ten minutes. A place that the server could not be told is kept under `~/.local/share/multiplex/places/` until it has it, or has something newer. Signing out removes these places.

The player marks movies and episodes watched at 90%. Skip Intro and Skip Credits follow server markers. From the credits on, or in the last five seconds without a marker, a card in the bottom right corner offers the next episode with Play Now and Dismiss. It counts down in the last five seconds and goes on when the episode has ended. With Auto Play off it does not count, and the player closes at the end.

## Offline video

Choose Download on a movie or episode with a direct Plex library part. The app streams the file to a private partial file and checks its length before publishing it under `~/.local/share/multiplex/downloads/`. When the connection is lost or the app is closed, the partial file stays, and the rest follows once the server answers. Length, ETag and date have to be the same as before, otherwise the download starts over: a Plex server ignores `If-Range`. HLS playlists cannot be saved. Open Downloads from the sidebar or press D. Each video is a poster with its size: point at it to play or delete it, or press it for its page. One on its way shows how far it is, with Cancel, and one that failed says why, with Try Again. The poster is saved beside the video, so it shows without a server. Downloads stay available when Plex cannot connect. It shows the last signed-in profile and server. Playback verifies the file digest and saves progress locally. Multiplex syncs progress and watched status when the server reconnects. You can also open a verified file with `--offline <path>`. Open the player's settings to switch embedded audio or subtitles while offline.

## Local automation

Pass `--mcp-port 8765` or set `MPX_DESKTOP_MCP_PORT=8765` to enable stateless MCP over HTTP at `http://127.0.0.1:8765/mcp`. Local processes can read the current selection and control playback without authentication. Leave it disabled on shared machines. Snapshot commands ignore this option.

Use `tools/list` for parameter schemas. The endpoint also accepts direct JSON-RPC methods `get_state`, `search`, `select_item`, `play`, `pause`, `seek`, `set_speed` (numeric `speed`), `switch_server` and `toggle_room`. Commands acknowledge queueing. Read `get_state` for the resulting selection, current search results and playback telemetry.

## Verification

```sh
cargo test -p mpx-desktop
cargo run -p mpx-desktop -- --snap multiplex.png --tree tree.json --scene room --settle
```

The video test uses FFmpeg with libx264 to generate a temporary clip. `--snap` uses deterministic mock frames. The available scenes are `home`, `room` and `player`. Add `--emulator http://127.0.0.1:32401` to hydrate the catalog before capture. The default integration test serves HTTP and WebSocket fixtures on an ephemeral loopback port, signs in two accounts, synchronizes them and verifies a Rune GPU PNG and accessibility tree.

Capture every major screen at 1440x900 against a private stress emulator (needs Bun). `--light` captures them all in light mode. Files keep the names of the v1 Web screens they are compared with.

```sh
cargo run -p mpx-desktop --example ui_audit -- --out /tmp/desktop-audit
```

Use `--snap-player` to capture a real decoded frame with the Rune player controls, without writing playback progress. For live PMS, supply `MPX_PLEX_TOKEN` instead of the emulator option. Omit the rating key to use the first available video. Use `--seek-secs 579 --select-subtitle 0` to seek to 579 seconds and wait for GStreamer to decode a cue from the first embedded text track. Track indices start at zero. If no cue arrives within the 20-second capture window, capture fails without writing a PNG. For a placement check with synthetic text, use `--subtitle-text "Sample caption"` instead.

```sh
cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32401 --snap-player intro.png --rating-key 204 --position-ms 6000
cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32401 --snap-player credits.png --rating-key 204 --position-ms 102000
```

Run these additional checks against a running local emulator. The second command requires mpv and uses null audio and video outputs.

```sh
MPX_TEST_EMULATOR=http://127.0.0.1:32401 cargo test -p mpx-desktop --test live_emulator --test next_episode -- --include-ignored
MPX_TEST_MPV_EMULATOR=http://127.0.0.1:32401 cargo test -p mpx-desktop --lib mpv_ipc_playback -- --ignored
```
