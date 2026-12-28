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

Start a room and invite your friends from Plex. Pause on one screen and it pauses on all of them.

Multiplex started when Plex announced the end of Watch Together. It has since become a full Plex client, with your movies, shows, live TV, music and photos, and native apps for desktop, phones, TVs and game consoles.

The web app is live at [multiplex.gg](https://multiplex.gg). Until the first release, you can build the others yourself: [Linux](apps/desktop/README.md), [Android and Android TV](apps/android/README.md), [iPhone, iPad and Apple TV](apps/apple/README.md), and [consoles](apps/consoles/README.md) from the Dreamcast to the PS4.

## Run it locally

```sh
bun install
bun --filter @multiplex/web dev
```

Then open <http://localhost:5173>. To try it without a Plex server, run `bun run emulate` too and open <http://localhost:5173/?emulator=http://127.0.0.1:32401>.

<sub>Film: <a href="apps/web/src/site/pictures/CREDITS.md">Caminandes: Llamigos</a>, © Blender Foundation, CC BY 4.0. Multiplex is not affiliated with Plex.</sub>
