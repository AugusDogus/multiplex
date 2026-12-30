# PlayStation 2

## Put it on your own PS2

You need a PS2 that already runs homebrew through [wLaunchELF](https://github.com/ps2homebrew/wLaunchELF). Setting that up is not covered here. You also need:

- a network connection by cable: a slim PS2 has the socket built in, an older one needs the network adapter. Your router has to hand out addresses (DHCP), which almost all do;
- a USB stick formatted as FAT32;
- if you want to stay signed in, a memory card with 41 KB free. The app never formats one.

1. Build it on a computer with Podman, from the root of this repository:

   ```sh
   make -C apps/consoles/ps2 podman-build
   ```

   This makes `apps/consoles/ps2/build/multiplex.elf`.

2. Copy `multiplex.elf` to the USB stick, and eject the stick properly.

3. Connect the network cable and the stick, start wLaunchELF, open FileBrowser and then `mass:`, and choose `multiplex.elf`. The PS2 reads USB slowly, so give it time.

4. A code appears. Enter it at [plex.tv/link](https://plex.tv/link) on a phone or computer.

To update, replace the file. To sign out, use the menu in the app. The sign-in is also a save called Multiplex on the memory card, which the console's own browser can delete.

### What to expect

It has been tried in the PCSX2 emulator, never on a real PS2, so please report what you see.

- Cross confirms, Circle goes back, Square plays and pauses, Start opens the options, and L1 and R1 skip.
- On a 16:9 TV, set Screen Size to 16:9 in the console's System Configuration. Pages then fill the wide screen. Otherwise everything is drawn for 4:3 and looks too wide.
- Films are small: at most 256 by 192, since the processor decodes them. That is an estimate of what it can keep up with.
- If it says that it is offline, check the cable and the console's clock. A wrong date makes secure connections fail.

### Collect a log

The console has nowhere to show a log, so a special build sends it to every computer on your network. Build it with

```sh
make -C apps/consoles/ps2 podman-build MPX_LOG=1
```

and copy it over as before. Before you start it, run this on a computer in the same network, and leave it running:

```sh
nc -klu 18194 | tee multiplex-ps2.log
```

`MPX_NET ready=1` means that the console has an address, and `MPX_PLEX pin_request=0` that the app reached plex.tv. If nothing arrives at all, the computer's firewall may block UDP port 18194, or the console has no network.

To report a problem, send the log, the model number from the back of the console, and a photo of the television. The log holds no token. It does show your server's ID and the sign-in code, which stops working once used. Use the normal build again afterwards.

## For engineers

| What      | How                                                                                                     |
| --------- | ------------------------------------------------------------------------------------------------------- |
| Picture   | 640x480, 480i or 480p, with 7.5% kept free at each edge                                                 |
| Memory    | 32 MiB, and 4 MiB of video memory on the GS                                                             |
| Toolchain | ps2dev (`ee-gcc`), ps2sdk and `ps2ip`, in the `multiplex-ps2dev` image, pinned by digest and `PINS.env` |
| Network   | `NetManInit`, `ps2ipInit` and DHCP                                                                      |
| Sign-in   | Memory card in either slot. Without one it lasts until power-off                                        |
| Emulator  | PCSX2 without a window (`scripts/smoke-pcsx2-headless.sh`)                                              |
| Not used  | The IPU, the console's MPEG-2 decoder                                                                   |

- Mbed TLS 3.6.3 and a minimal LGPL FFmpeg 7.1.1 (H.264, MPEG-2 and AAC) are on by default.
- **Randomness**: the console has no generator, so keys come from the jitter between scanlines and the processor's clock. TLS does not start if that looks stuck.
- **Video**: the server is asked for at most 256x192 at 300 kbps, which is 256x144 for a widescreen film. The quality menu offers 192x144 at 200 kbps for a slow network. The EE decodes H.264.
- **Drawing**: the GS draws the interface from the Dreamcast's quad converter (`ps2_gs.c`) and scales the film under it. A page that has not changed is not built again, and under a film it is sent again as it is.
- **In PCSX2**, against the local Plex emulator: 60 frames a second while browsing. A real film at 24 fps plays in real time, with 17 ms to decode a 256x144 picture, about 23 of the 24 pictures shown each second, with the controls up or hidden, and unbroken sound.
- **On a real console**: PCSX2 does not model the processor's cache misses. By the estimate of `host-sim/estimate`, a real one needs 22 ms for that picture, and 37 ms at 320x180, which is why the app asks for no more.
- **The memory card**: the sign-in is kept on the first formatted card, in two copies, so that pulling the card out during a save loses nothing. A card is never formatted.

[ENGINEERING.md](../ENGINEERING.md) has what all consoles share.
