<h1 align="center">Multiplex</h1>

<p align="center">A third-party Plex client for watching TV shows and movies with your friends in perfect sync.</p>

<p align="center">
  <a href="https://multiplex.gg"><strong>Open the web app</strong></a> ·
  <a href="docs/status.md">Platforms</a> ·
  <a href="CONTRIBUTING.md">Development</a>
</p>

<p align="center">
  <a href="https://multiplex.gg">
    <img src=".github/readme/hero.webp" width="100%" alt="The same film playing in Multiplex on a TV, an old TV, a laptop and a phone. A tap on the phone pauses all four at once.">
  </a>
</p>

Multiplex started when Plex announced the end of Watch Together. Start a room, invite your friends from Plex, and when anyone pauses, plays or skips, it happens for everyone. It has since grown into a full Plex client that you can use on your own, too.

It talks straight to Plex and your own server. There is no Multiplex account.

## Features

- **Watch Together.** Everyone uses their own Plex account and their own app. Someone on a phone, someone on a TV and someone in a browser can share a room.
- **Your whole library.** Movies, shows, live TV with a guide, music and photos, from every server you have access to, with your watchlist, playlists and progress.
- **A proper player.** Quality, audio tracks, subtitles, playback speed, Skip Intro and Skip Credits, and the next episode when one ends.
- **Downloads.** Save something for later and watch it without the server.
- **Themes.** Use any color theme from Open VSX, the ones made for VS Code, on the web and on Linux.

<p align="center">
  <img src=".github/readme/library.webp" width="49%" alt="A movie library in the desktop app, with twelve posters beside the sidebar.">
  <img src=".github/readme/tv.webp" width="49%" alt="Home on Apple TV, with Sintel selected in Continue Watching.">
</p>

## Apps

The web app is live at [multiplex.gg](https://multiplex.gg). The others have no downloads yet, so for now you build them yourself.

| App                                               | Built with                       |
| ------------------------------------------------- | -------------------------------- |
| [Web](apps/web)                                   | TypeScript, React and Effect     |
| [Linux desktop](apps/desktop/README.md)           | Rust, Rune and GStreamer         |
| [Android and Android TV](apps/android/README.md)  | Kotlin and Jetpack Compose       |
| [iPhone, iPad and Apple TV](apps/apple/README.md) | Swift and SwiftUI                |
| [Game consoles](apps/consoles/README.md)          | C, from the Dreamcast to the PS4 |

Each app is native to its platform, and they all follow [the same rules](spec/conformance/README.md) for staying in sync. [Platforms](docs/status.md) says how far along each one is.

## Run it locally

You need [Bun](https://bun.sh).

```sh
git clone https://github.com/AugusDogus/multiplex.git
cd multiplex
bun install
bun --filter @multiplex/web dev
```

Then open <http://localhost:5173> and sign in with Plex.

No Plex server? Run `bun run emulate` in a second terminal for a stand-in with made-up movies, and open <http://localhost:5173/?emulator=http://127.0.0.1:32401>. Press **Connect**, then **Approve PIN**.

[Development](CONTRIBUTING.md) covers the tests and the other apps.

<sub>Pictures: <a href="apps/web/src/site/pictures/CREDITS.md">open movies by the Blender Foundation</a>, CC BY. Multiplex is not affiliated with Plex.</sub>
