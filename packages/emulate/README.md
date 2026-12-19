# Local Plex and Watch Together emulator

Run `bun run emulate` from the workspace root. Tests can use `startEmulator(0)`
and await `stop()` in cleanup. Each instance keeps its own state in memory.
Use synthetic accounts only. PINs and tokens are predictable, test controls
are public, and the server binds to loopback.

1. POST to `/api/v2/pins`. POST to `/emulate/pins/<id>/approve` to link it.
2. Poll `GET /api/v2/pins/<id>` for `authToken`. Send it as `X-Plex-Token`
   in headers or the query string for user, resource, library and room calls.
3. Browse `/library/sections` and `/library/sections/<id>/all`. Follow
   `Media[].Part[].key` for playable items. The VOD fixture repeats eight
   seconds of H.264/AAC for two minutes. Offsets are in seconds. The live
   channel serves a rolling HLS window and a continuous MPEG-TS stream.
4. POST a JSON object with optional `title`, `sourceUri` and numeric `users`
   to `/rooms`. Other users can POST to `/rooms/<id>/join`.
5. Open `ws://127.0.0.1:32401/ws?X-Plex-Token=<token>` and send one JSON
   frame per message. Replace the room name with the returned ID.

```jsonl
{"Hello":{"version":"1.6.4","username":"alice","room":{"name":"room-1"}}}
{"Set":{"ready":{"isReady":true}}}
{"State":{"commandId":1,"playstate":{"paused":false,"position":12,"doSeek":true}}}
{"Chat":{"id":"m1","body":"Ready?"}}
{"Reaction":{"id":"r1","emoji":"popcorn"}}
```

The server also accepts legacy SyncPlay usernames and
`ignoringOnTheFly` counters. Playback positions use seconds. A late peer
gets the latest playback state and up to 100 chat messages. Reactions
only reach connected peers.

POST `{"latencyMs":50,"dropNext":1,"staleResources":true}` to
`/emulate/fault` to replace fault settings. Drops consume the next HTTP
request (503) or incoming WebSocket frame (discarded). Stale discovery
advertises an offline resource. POST `{}` to clear faults, or POST to
`/emulate/reset` to disconnect peers and clear accounts, rooms and faults.

## Library and playback

Discovery advertises Multiplex Local and Multiplex Archive at one origin.
Only Local matches `/identity`. The stale resource fault advertises a single
unreachable Local server.

- List profiles at `/api/v2/home/users`. POST to `/api/v2/home/users/<uuid>/switch`
  for a profile token. Append `?pin=1234` for the protected fixture.
  `/api/users` returns friends as XML.
- Read the live guide at `/tv.plex.providers.epg.xmltv:73/grid` or
  `/tv.plex.providers.epg.xmltv:73/hubs/onnow/all`. Keep the colon literal.
- Page section results with `X-Plex-Container-Start` and `X-Plex-Container-Size`
  in headers or query parameters. Sorting, for example `sort=titleSort:asc`
  or `sort=year:desc`, happens before paging.
- Follow `/library/metadata/201/children` to the seasons of Orbital. Movie
  and episode details include stream descriptions and intro/credits markers.
  Add `includeMarkers=1` to include markers in listings. Stream descriptions
  are synthetic and the underlying HLS fixture stays the same.
- Search with `/hubs/search?query=Orbit`. Resume from `/hubs/continueWatching`.
  The initial position in First Light is 30 seconds.
- Send GET or POST to `/:/timeline?ratingKey=101&state=paused&time=40000&duration=120000`.
  Time and duration are milliseconds. At 90% or later, the item counts as
  watched and its resume position clears. Use `/:/scrobble` or `/:/unscrobble`
  with `identifier=com.plexapp.plugins.library&key=101` to set watched state.
  Completion counts once per playback. Use a fresh `X-Plex-Session-Identifier`
  or `session` for each replay. The optional emulator query parameter `sequence`
  orders updates within a session. Retries keep their original sequence.
  Without a session ID, restart with `playing` at zero or a newer sequenced
  `playing` report below 10%.
  Progress is shared within an emulator instance. Reset restores the seed.
- Start a tracked HLS session with `GET /video/:/transcode/universal/start.m3u8?session=film`
  and release it with `GET /video/:/transcode/universal/stop?session=film`.
  The same routes under `/music/` use the shared HLS fixture. Check
  `activeTranscodes` at `/emulate/status`. Reset clears all sessions.
- An approved token can read active room summaries at `/emulate/rooms`.
  The regular `/rooms` listing still requires membership.
