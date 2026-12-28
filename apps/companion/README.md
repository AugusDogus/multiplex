# Multiplex companion

An optional Effect v4 and Bun service that provides Watch Together link previews, guest invitations and LAN stream plans. Clients can authenticate, discover servers, play media and sync directly with Plex without this service.

It is not deployed anywhere yet. `multiplex.gg` serves only the web app, so the addresses below that name it work only where you host the companion yourself.

## Self-host next to Plex

From the repository root, replace the example LAN address with your server's address. Omit the allowlist to disable LAN planning. Set `COMPANION_OPERATOR_KEY` to a fresh random secret of at least 32 characters, such as the output of `openssl rand -hex 32`. Keep it in the operator environment and out of client apps.

```sh
docker build -f apps/companion/Dockerfile -t multiplex-companion . && \
docker run -d --name multiplex-companion --restart unless-stopped \
  -p 32403:32403 -e COMPANION_OPERATOR_KEY \
  -e COMPANION_PUBLIC_ORIGIN=http://192.168.1.10:32403 \
  -e COMPANION_LAN_ALLOWLIST=192.168.1.10:32400 multiplex-companion
```

Check `GET /health`. Run one instance. No database, volume or Plex credentials are required. Keep this example on a trusted LAN. For public use, terminate TLS at a reverse proxy, set the public HTTPS origin, rate-limit requests and keep LAN planning disabled. Never log request bodies or Authorization headers.

| Setting                            | Default                    | Purpose                                                                                                                             |
| ---------------------------------- | -------------------------- | ----------------------------------------------------------------------------------------------------------------------------------- |
| `HOST`, `PORT`                     | `127.0.0.1`, `32403`       | Docker listens on `0.0.0.0` inside the container.                                                                                   |
| `COMPANION_PUBLIC_ORIGIN`          | `https://multiplex.gg`     | Trusted origin for share links and the bundled OpenGraph image.                                                                     |
| `COMPANION_WEB_ORIGIN`             | `https://app.multiplex.gg` | Launch the web SPA at `/?roomId=<id>`.                                                                                              |
| `COMPANION_OPERATOR_KEY`           | unset                      | Preview registration and ticket issuance return 401 if missing or shorter than 32 characters.                                       |
| `COMPANION_LAN_ALLOWLIST`          | empty                      | Comma-separated exact hosts, e.g. `plex.home,192.168.1.10:32400,[fd00::1]:32400`. Bare hosts permit only port 32400.                |
| `APPLE_TEAM_ID`                    | `ABCDE12345` (placeholder) | Apple team prefix for `gg.multiplex.app` and `gg.multiplex.ios`. Set your real ten-character team ID before shipping.               |
| `ANDROID_SHA256_CERT_FINGERPRINTS` | empty                      | Comma-separated `AA:BB:...` signing certificate fingerprints for `gg.multiplex.android`. Empty publishes `[]` (no App Links claim). |

Both origins must be bare HTTP(S) origins. Malformed team IDs or fingerprints prevent startup. Incoming Host and forwarded headers never select link destinations.

## HTTP

Use JSON bodies. The two operator endpoints require `Authorization: Bearer <COMPANION_OPERATOR_KEY>` on both the REST and capability routes. Authorize the host and requested item before calling these endpoints from a trusted integration. The companion cannot establish Plex ownership.

| Route                                                                             | Contract                                                                                                                                                                                           |
| --------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `POST /api/rooms/preview` (operator)                                              | Send `{"roomId":"movie-night","title":"The Film","roomName":"Friday","hostName":"Sam","participantCount":3}` (count optional) to receive a share URL. Anyone with the link can read this metadata. |
| `GET /r/movie-night`                                                              | HTML with OpenGraph tags and explicit links to `multiplex://room/movie-night` and the SPA.                                                                                                         |
| `GET /watch/movie-night`                                                          | Same HTML, OpenGraph tags and deep link as `/r/movie-night`. Both paths support Universal Links and App Links.                                                                                     |
| `GET /og/movie-night.svg`                                                         | 1200×630 monochrome SVG card with the escaped title, host and participant count. The PNG stays the primary `og:image` because several unfurlers reject SVG.                                        |
| `GET /.well-known/apple-app-site-association`, `GET /.well-known/assetlinks.json` | iOS/tvOS Universal Links and Android App Links for `/r/*` and `/watch/*`.                                                                                                                          |
| `GET /api/unfurl?roomId=movie-night`                                              | JSON metadata and launch URLs. Request `text/html` for the same HTML as the share link.                                                                                                            |
| `POST /api/guest/tickets` (operator)                                              | Send `{"roomId":"movie-night","serverId":"pms-1","ratingKey":"123","guestLabel":"Alex","maxUses":1,"ttlSeconds":900}` to receive a ticket and Unix millisecond expiry.                             |
| `POST /api/guest/verify`                                                          | Send `{"ticket":"..."}` to consume **one use** and receive `scope`, `expiresAt` and `remainingUses`. Enforce that exact room, server and item at join time.                                        |
| `GET /api/lan/profile`                                                            | List all profiles or select one with `?console=gamecube`, `wii`, `ps2` or `xbox`.                                                                                                                  |
| `POST /api/lan/stream-plan`                                                       | Send `{"console":"ps2","serverUrl":"http://192.168.1.10:32400","ratingKey":"123"}` to get a profile, transcode parameters and a token-free HLS playlist URL.                                       |

Previews expire after 10 minutes or eviction from the 1,024-room cache. Missing previews show a generic invitation. External social networks may cache their own copies.

Guest tickets are signed with HMAC-SHA256 and readable by their holders. Keep them private. They grant no Plex credentials or general server access. The lifetime defaults to 900 seconds (maximum 14,400). Uses default to one (maximum 32). Restarting discards the signing key and previews. Eviction from the 4,096-ticket redemption cache invalidates the ticket. Invalid bodies return 400. Rejected tickets and disallowed stream targets return 422.

LAN plans select H.264 at 240×180 for GameCube, 640×360 for Wii and 640×480 for Original Xbox. PS2 uses 640×480 MPEG-2 for its IPU. Every plan requests `waitForSegments=1`. The companion never resolves or fetches a target, forwards credentials or proxies media. Only allowlist names whose DNS you control. Clients connect to Plex directly and must validate the destination before sending their own credentials.

## Capabilities and local development

Use `GET /capabilities`, `GET /openapi.json` and `POST /capabilities/companion.<operation>`. Operations are `health`, `registerPreview`, `issueGuestTicket`, `verifyGuestTicket` and `planConsoleStream`.

From `apps/companion`, start the service with `bun run start`. The CLI and MCP stdio adapter use the same running service over loopback on `PORT`. Only give trusted tools the operator key.

```sh
bun src/main.ts --help
bun src/main.ts companion.health --json
bun src/main.ts mcp
```
