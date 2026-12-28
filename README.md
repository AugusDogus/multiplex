# Multiplex

Watch your [Plex](https://www.plex.tv) library with friends, in sync, on whatever screen each of you has.

<p align="center">
  <img src="apps/web/src/site/pictures/apple-tv-home.webp" alt="Multiplex on Apple TV: Home with a large picture from Sintel, Continue Watching and the watchlist">
</p>

Multiplex started when Plex announced the end of Watch Together. It has grown into a full Plex client: on the web, on the desktop, on phones, on TVs, and on game consoles back to the Dreamcast.

**[Open it in your browser](https://multiplex.gg)** and sign in with Plex. There is nothing to install and no Multiplex account.

## Features

- **Watch Together.** Invite friends from Plex. When one of you pauses, plays or skips, it happens for everybody, and players that drift are brought back into step.
- **Your whole library.** Films, shows, Live TV, music and photos, with your progress, watchlist and playlists.
- **A proper player.** Quality, audio, subtitles, speed, Skip Intro, Skip Credits and the next episode.
- **Native apps.** Each one is built for its own screen, not a website in a box.
- **No server of ours.** Every app talks to Plex and to your Plex server directly.

<p align="center">
  <img src="apps/web/src/site/pictures/ipad-title.webp" width="59.4%" alt="The page of the film Spring on an iPad">
  <img src="apps/web/src/site/pictures/iphone-home.webp" width="19.0%" alt="Home on an iPhone">
  <img src="apps/web/src/site/pictures/android-phone-title.webp" width="18.6%" alt="The page of the film Sprite Fright on an Android phone">
</p>

## Apps

| App                                                                 | How to get it                                                       |
| ------------------------------------------------------------------- | ------------------------------------------------------------------- |
| **Web**                                                             | [multiplex.gg](https://multiplex.gg)                                |
| **Linux desktop**                                                   | [Build it](apps/desktop/README.md)                                  |
| **Android and Android TV**                                          | [Build it](apps/android/README.md)                                  |
| **iPhone, iPad and Apple TV**                                       | [Build it](apps/apple/README.md)                                    |
| **Dreamcast, GameCube, Wii, PS2, PS3, PS4, Xbox, Xbox One, Switch** | [Build it](apps/consoles/README.md). They play in emulators so far. |
| **PS5 and Xbox 360**                                                | Early experiments                                                   |

There are no releases yet: every app gets a full design pass first. [How far each app is](docs/status.md) has the details, down to frame rates.

Got a console that runs homebrew? [Trying Multiplex on it](apps/consoles/README.md) is the most useful thing you can do for this project.

## Development

You need [Bun](https://bun.sh) 1.4 or newer.

```sh
git clone https://github.com/AugusDogus/multiplex.git
cd multiplex
bun install
bun --filter @multiplex/web dev
```

Open <http://localhost:5173>. No Plex account at hand? Run `bun run emulate` in a second terminal and open <http://localhost:5173/?emulator=http://127.0.0.1:32401>.

[CONTRIBUTING.md](CONTRIBUTING.md) has the rest. Most of the code is written by AI agents, directed by [AugusDogus](https://github.com/AugusDogus): [how it is checked](docs/status.md#how-ai-was-used).

## License

[MIT](LICENSE.md), with [third-party parts](apps/consoles/ENGINEERING.md#licensing-and-third-party-code) under their own licenses. The pictures show open films by the Blender Foundation, CC BY ([credits](apps/web/src/site/pictures/CREDITS.md)), in emulators and simulators.

Multiplex is not affiliated with or endorsed by Plex.
