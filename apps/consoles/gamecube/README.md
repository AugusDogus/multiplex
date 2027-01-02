# Nintendo GameCube

## Put it on your own GameCube

You need a GameCube that can start homebrew, for example with [Swiss](https://github.com/emukidid/swiss-gc), and a Broadband Adapter (DOL-015) with a cable to your router. To stay signed in, you need a memory card in Slot A.

1. Build it on a computer with Podman, from the root of this repository:

   ```sh
   make -C apps/consoles/gamecube podman-build
   ```

   This makes `apps/consoles/gamecube/build/multiplex.dol`.

2. Copy `multiplex.dol` to where your homebrew loader finds it, and start it from there.

3. A code appears. Enter it at [plex.tv/link](https://plex.tv/link) on a phone or computer.

It has been tried in the Dolphin emulator, never on a real GameCube. Version 1 of Multiplex, which was a different program, did run on one. It sometimes went back to Swiss on the first start after the console had been off, and starting it again helped. Whether this version does that too is not known.

A confirms, B goes back, Y opens the options, Start plays and pauses, and L and R skip. Holding L or R runs through the film.

## For engineers

| What      | How                                                                                          |
| --------- | -------------------------------------------------------------------------------------------- |
| Picture   | 640x480, 480i or 480p, with 7.5% kept free at each edge                                      |
| Memory    | 24 MiB (MEM1)                                                                                |
| Toolchain | devkitPPC and libogc 3.1.0, with Mbed TLS 3.6.3 and FFmpeg 7.1.1                             |
| Network   | `libbba`, with DHCP                                                                          |
| Sign-in   | Memory card in Slot A. Without one it lasts until power-off                                  |
| Emulator  | Dolphin 2609, with its built-in adapter or a TAP interface (`scripts/launch-dolphin-tap.sh`) |

Everything else is shared with the Wii: see [`gx-common`](../gx-common/README.md), and [ENGINEERING.md](../ENGINEERING.md) for what all consoles share.
