# Nintendo Switch

## Put it on your own Switch

You need a Switch that already runs homebrew through [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere) and the [Homebrew Menu](https://github.com/switchbrew/nx-hbmenu). Setting that up is not covered here. The app is one file, needs no keys or firmware files, and changes nothing on the console outside its own folder.

1. Build it on a computer with Podman, from the root of this repository:

   ```sh
   make -C apps/consoles/switch podman-build
   ```

   This makes `apps/consoles/switch/build/multiplex.nro`.

2. Turn the console off, put its microSD card in the computer, and copy the file so that the card has:

   ```
   switch/
     multiplex/
       multiplex.nro
   ```

   Eject the card properly before you take it out.

3. Put the card back, start Atmosphère, and connect the console to the internet in System Settings.

4. Open the Homebrew Menu and choose Multiplex. With Atmosphère's own settings, opening the Album does this. Holding R while you start a game does it too, and gives the app more memory. Multiplex does not need that.

5. A code appears. Enter it at [plex.tv/link](https://plex.tv/link) on a phone or computer.

To update, replace `multiplex.nro`. Your sign-in stays, in the same folder. To remove the app and its sign-in, delete the `multiplex` folder.

If the console and the computer are on the same network, you can try a build without taking the card out: press Y in the Homebrew Menu, then run `nxlink -a <Switch address> apps/consoles/switch/build/multiplex.nro`. `nxlink` comes with [devkitPro](https://devkitpro.org).

### What to expect

It has been tried in the Ryubing emulator, never on a real Switch, so please report what you see. Most useful are whether the code appears, whether Home moves smoothly, and whether a film plays without stuttering, with the quality you chose in the player's settings.

- A confirms and B goes back. + pauses, − opens the options, and L and R skip. The touch screen works in handheld mode.
- The picture is 1280 by 720, also in the dock.
- If it says that it is offline, check the console's network settings and its clock. A wrong date makes secure connections fail.

## For engineers

| What      | How                                                                          |
| --------- | ---------------------------------------------------------------------------- |
| Picture   | 1280x720. It fills the handheld screen, and the system scales it in the dock |
| Memory    | 4 GiB, of which the app uses at most 1                                       |
| Toolchain | devkitA64 and `libnx`, in the `multiplex-devkita64` image                    |
| Network   | `socketInitializeDefault`                                                    |
| Sign-in   | `sdmc:/switch/multiplex`. If it cannot be written, until the app closes      |
| Emulator  | Ryubing 1.4.0, without keys (`scripts/smoke-ryujinx.sh`)                     |
| Not used  | The NVDEC video chip, and so 1080p in the dock                               |

- The default build links devkitPro's switch-mbedtls 2.28.10, pinned by the image digest, and a minimal LGPL FFmpeg 7.1.1 with its NEON code, pinned by checksum. H.264, MPEG-2 and AAC are decoded on the CPU, and sound goes to `audout`.
- **Randomness**: the system's `csrng` service is opened before TLS, and the app stays offline without it, because switch-mbedtls reports success with an unfilled buffer when that service is closed. WebSocket nonces come from `randomGet`.
- Buttons follow Nintendo's own A (confirm) and B (back), on Joy-Con, the Pro Controller and in handheld mode.

### Video

The Switch decodes on the CPU. FFmpeg uses three threads, one on each core an app may use, at the lowest priority, so the interface and its drawing always go first.

These are estimates too, made the same way as above: FFmpeg with the Switch's settings, decoding 11 seconds of an open film (Tears of Steel) as Plex would send it. Milliseconds a picture takes on one core:

| Quality          | Average | One picture in 20 takes over | Slowest |
| ---------------- | ------- | ---------------------------- | ------- |
| 720p at 4 Mbps   | 30      | 40                           | 58      |
| 720p at 2 Mbps   | 25      | 30                           | 43      |
| 480p at 1.5 Mbps | 12      | 17                           | 34      |

Drawing adds about 9 ms, or 13 with the controls showing. Three cores have 125 ms for each picture of a 24 fps film, so 720p at 4 Mbps needs about a third of them. Were everything twice as slow as estimated, it would still fit at 24 and 30 fps. That is why 720p at 4 Mbps stays the default.

At 60 fps there are only 50 ms, and 720p needs most of them. 480p is the choice there, such as for some live channels. Nothing makes that choice on its own yet.

**The hardware decoder** (NVDEC) would leave the CPU nearly idle and make 1080p possible in the dock. It is reachable from homebrew: averne's [`nvtegra` branch of FFmpeg](https://github.com/averne/FFmpeg/tree/nvtegra) decodes H.264 with it on the Switch. Its files are under the GPL, though, and this app is built without GPL code. What it would take:

1. Decide on the licence: accept the GPL for the Switch app, or write our own from NVIDIA's [published class headers](https://github.com/NVIDIA/open-gpu-doc/tree/master/classes/video) (MIT).
2. Decode one stream into the decoder's memory: the channel, its buffers, and the picture setup for H.264. The `nvtegra` files for this are about 65 KB of source.
3. Show it. Its pictures are in tiles, so the graphics chip has to scale them and lay the controls over them, which the format `MPX_FB_PIX_ABGR8888_OVER_VIDEO` is made for. This also needs a small GPU output in `switch_hal.c`, where there is none today.
4. Fall back to the CPU for what the chip refuses.

[ENGINEERING.md](../ENGINEERING.md) has what all consoles share.
