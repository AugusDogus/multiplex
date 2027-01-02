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
```

The server also accepts legacy SyncPlay usernames and
`ignoringOnTheFly` counters. Playback positions use seconds. A late peer
gets the latest playback state. A username that is already connected gets an
underscore, as on SyncPlay's server; `Hello` answers with the name in use.

A change is announced to every peer, also to whoever made it, with a server
counter in `ignoringOnTheFly`. Until a peer sends that counter back it gets no
more ticks, and every `State` it sends is ignored.

POST `{"latencyMs":50,"dropNext":1,"staleResources":true}` to
`/emulate/fault` to replace fault settings. Drops consume the next HTTP
request (503) or incoming WebSocket frame (discarded). Stale discovery
advertises an offline resource. POST `{}` to clear faults, or POST to
`/emulate/reset` to disconnect peers and clear accounts, rooms and faults.
`{"pieceMs":200}` sends the files of songs in pieces with that pause between
them, which leaves time to do something while one is on its way.

POST `{"key":"/library/parts/403/1700000000/file.mp3"}` to `/emulate/replace` to put another
file where that song's was, also while the first is being sent. It has the same size, or
the number of `bytes` you add, and is not music: every byte is the number of its version. Reset brings
the first one back.

## Library and playback

Discovery advertises Multiplex Local and Multiplex Archive at one origin.
Only Local matches `/identity`. The stale resource fault advertises a single
unreachable Local server.

With `startEmulator(0, { fixture: "stress" })` Archive answers as itself: it has
the same titles under the same numbers, its own watch history, and one library
that the account has pinned. A third server is listed and never answers.

- List profiles at `/api/v2/home/users`. POST to `/api/v2/home/users/<uuid>/switch`
  for a profile token. Append `?pin=1234` for the protected fixture.
  `/api/users` returns friends as XML.
- Start with `MPX_EMULATE_GUEST=1`, or `startEmulator(port, { guest: true })`, for a third profile,
  Guest. It asks for no PIN and has no server: `/api/v2/resources` answers it with an empty list.
- Read the live guide at `/tv.plex.providers.epg.xmltv:73/grid` or
  `/tv.plex.providers.epg.xmltv:73/hubs/onnow/all`. Keep the colon literal.
- Page section results with `X-Plex-Container-Start` and `X-Plex-Container-Size`
  in headers or query parameters. Sorting, for example `sort=titleSort:asc`
  or `sort=year:desc`, happens before paging.
- Follow `/library/metadata/201/children` to the seasons of Orbital. Movie
  and episode details include stream descriptions and intro/credits markers.
  Add `includeMarkers=1` to include markers in listings. Stream descriptions
  are synthetic and the underlying HLS fixture stays the same.
- Search with `/hubs/search?query=Orbit`. The collection hub is always listed, and is
  empty unless the request has `includeCollections=1`. Resume from `/hubs/continueWatching`.
  The initial position in First Light is 30 seconds.
- Send GET or POST to `/:/timeline?ratingKey=101&state=paused&time=40000&duration=120000`.
  Time and duration are milliseconds. At 90% or later (99.1% for audio), the
  report clears the resume position, and counts a view if the item was last
  heard of past its start and before that point. Seeking back and reaching it
  again counts again; a lone report from the end counts nothing. Use
  `/:/scrobble` or `/:/unscrobble` with
  `identifier=com.plexapp.plugins.library&key=101` to set watched state. As on a
  real server, each scrobble is a view of its own, so scrobbling an item that
  also plays to its end counts two. A stopped `X-Plex-Session-Identifier` or `session`
  changes nothing any more, so use a fresh one for each replay. The optional emulator query parameter `sequence`
  orders updates within a session. Retries keep their original sequence.
  Progress is shared within an emulator instance. Reset restores the seed.
- `/status/sessions` lists whoever plays, from their reports until they stop, and
  `/status/sessions/history/all` what was seen to its end, with the filters `accountID`,
  `librarySectionID`, `metadataItemID`, `viewedAt>` and `viewedAt<`, `sort=viewedAt:desc` and pages. It
  starts with 160 made-up plays over more than a year, two of them of titles that were deleted. `/accounts`
  names the people. A server calls its owner 1, and only the owner may ask for the sessions and the
  accounts; anyone else gets 403, and a history of their own plays.
- POST `[{"account":81,"ratingKey":"203","offset":60000,"converts":["video","audio"],"kbps":4200,"device":"Pixel"}]`
  to `/emulate/watching` to have people watch who are not there. `converts`, `state`, `product` and
  `local` are optional too. Each list takes the place of the last one, and `[]` sends everybody home.
- A `stopped` report ends every file under `/library/parts` that is being sent to the
  same account, whatever title or client it is about, before it is answered. A real
  server does this too, so open the next song only after the answer. Songs are small:
  a request for bytes from 0 gets one in pieces, and other requests get theirs at once
  unless `pieceMs` is set. Files need a token.
- Files have a strong `ETag` and a `Last-Modified`, but `If-Range` is ignored, as on a real
  server. After a file was replaced, the rest of the old one is answered with `206` and the
  rest of the new one, so a client has to compare the `ETag` itself.
- Start a tracked HLS session with `GET /video/:/transcode/universal/start.m3u8?session=film`
  and release it with `GET /video/:/transcode/universal/stop?session=film`.
  The same routes under `/music/` use the shared HLS fixture. Check
  `activeTranscodes` at `/emulate/status`. Reset clears all sessions. The pieces of a session that
  was released or cleared are answered with 404 and, as on a real server, without CORS headers, so a
  page in a browser cannot tell that from a network that is gone.
- An approved token can read active room summaries at `/emulate/rooms`.
  The regular `/rooms` listing still requires membership.

## Real films in the pictures

The made-up movies and their drawn artwork suit tests, not pictures of the apps for people. Point
`MPX_EMULATE_FILMS`, or `startEmulator(port, { films })`, at a folder to show real films instead:

```sh
MPX_EMULATE_FILMS=~/open-films bun run emulate
```

The folder is yours to fill and does not belong in the repository. Its `films.json` lists the films:

```json
[
  {
    "title": "Sintel",
    "year": 2010,
    "seconds": 888,
    "summary": "A girl searches for the dragon she raised.",
    "director": "Colin Levy",
    "poster": "sintel.jpg",
    "art": "sintel-wide.jpg",
    "video": "sintel",
    "resume": 200
  }
]
```

- `poster` is 2:3 and `art` 16:9, as JPEG, PNG or WebP. `blur` is ignored for them.
- `video` is optional: a folder of two-second segments. Without it the film plays the usual clip.
- `resume` is optional: seconds already watched, for Continue Watching. The last four films are the
  watchlist.
- The films get no rating, cast, markers or chapters, so nothing untrue is shown about them.
- Shows, music, photos and Live TV stay as they are.

Cut a film into segments with FFmpeg. Consoles want H.264 without B-frames, and every client keeps
time by the sound, so keep an audio track. The time stamps start at 10 s, as Plex has them:

```sh
ffmpeg -i film.mp4 -vf scale=-2:720 -r 24 -c:v libx264 -bf 0 -g 48 -keyint_min 48 -sc_threshold 0 \
  -pix_fmt yuv420p -c:a aac -ac 2 -max_delay 5000000 -f segment -segment_time 2 \
  -segment_format mpegts film/%d.ts
```

Use only films whose license allows it, and credit them where the pictures are shown. The Blender
Foundation's open films are mostly CC BY, each on its own terms: Agent 327 is CC BY-ND, for example.
