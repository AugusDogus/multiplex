# Nintendo Wii

## Put it on your own Wii

You need a Wii with the Homebrew Channel, an SD card, and a connection to the internet set up in the Wii's own settings.

1. Build it on a computer with Podman, from the root of this repository:

   ```sh
   make -C apps/consoles/wii podman-build
   ```

   This makes `apps/consoles/wii/build/boot.dol`.

2. Copy the file so that the SD card has:

   ```
   apps/
     multiplex/
       boot.dol
   ```

3. Put the card in the console, open the Homebrew Channel and choose Multiplex.

4. A code appears. Enter it at [plex.tv/link](https://plex.tv/link) on a phone or computer.

It has been tried in the Dolphin emulator, never on a real Wii. The sign-in is kept in the console's own memory (NAND).

## Controllers

| Wii            | Remote                | Remote sideways       | Classic Controller |
| -------------- | --------------------- | --------------------- | ------------------ |
| Accept / Back  | A / B                 | 2 / 1                 | a / b              |
| Skip and scrub | - / + (hold to scrub) | - / + (hold to scrub) | L / R, ZL / ZR     |
| Options        | HOME                  | HOME                  | HOME               |
| Play / Pause   | A in the player       | 2 in the player       | +                  |

Pressing 1 or 2 turns the Remote on its side, and A or B turns it back. The Nunchuk's stick moves like the control pad. A GameCube controller works too, and the hints on screen follow the controller in use.

Pointing the Remote at the screen moves focus to what is under the pointer, and A presses what is lit up. Tabs, letters, the seek bar and a tile that is cut off do nothing until A is pressed on them. Holding the pointer past an edge of the page, or on a tile that is cut off, moves on one step every 0.65 seconds. The pointer never argues with the control pad: a direction hides it, focus only follows it while it moves, and it takes a deliberate swing to bring it back, a wider one during a film. It also hides when the Remote is put down or points away.

## For engineers

| What      | How                                                                                             |
| --------- | ----------------------------------------------------------------------------------------------- |
| Picture   | 640x480, 480i or 480p, with 7.5% kept free at each edge. On a 16:9 TV pages use the whole width |
| Memory    | 88 MiB (MEM1 and MEM2)                                                                          |
| Toolchain | devkitPPC, libogc 3.1.0 and `wiiuse`, with Mbed TLS 3.6.3 and FFmpeg 7.1.1                      |
| Network   | `net_init`, through IOS                                                                         |
| Sign-in   | NAND                                                                                            |
| Emulator  | Dolphin 2609 (`scripts/launch-dolphin-wii.sh`)                                                  |

Everything else is shared with the GameCube: see [`gx-common`](../gx-common/README.md), and [ENGINEERING.md](../ENGINEERING.md) for what all consoles share.
