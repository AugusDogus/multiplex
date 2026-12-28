# PlayStation 3

## Put it on your own PS3

You need a PS3 that already runs homebrew, with custom firmware or HEN. Setting that up is not covered here. You also need a USB stick formatted as FAT32.

1. Build it on a computer with Podman, from the root of this repository:

   ```sh
   make -C apps/consoles/ps3 podman-build
   ```

   This makes `apps/consoles/ps3/build/multiplex.pkg`.

2. Copy `multiplex.pkg` to the top folder of the USB stick, and eject the stick properly.

3. Put the stick in the console. With HEN, enable it first. In the Game column open Package Manager, then Install Package Files, then the entry for USB, and choose `multiplex.pkg`. The names differ a little between versions.

4. Start Multiplex from the Game column. The console has to be connected to the internet in its own Network Settings.

5. A code appears. Enter it at [plex.tv/link](https://plex.tv/link) on a phone or computer.

To update, install the new package over the old one. Your sign-in stays. To remove the app, delete it in the Game column. The sign-in is in the folder `/dev_hdd0/data/multiplex`.

### What to expect

It has been tried in the RPCS3 emulator, installed from this package, never on a real PS3. Please report what you see. Most useful are whether the code appears, whether Home moves smoothly, whether a film plays without stuttering, and whether it still does at 720p. Films start at 480p, because we estimate that a real PS3 is too slow for 720p; pick 720p in the quality menu.

- Cross confirms, Circle goes back, Square plays and pauses, Start opens the options, and L1 and R1 skip.
- If it says that it is offline, check the console's network settings and its clock. A wrong date makes secure connections fail.

### Collect a log

Build with

```sh
make -C apps/consoles/ps3 podman-build MPX_LOG=1
```

and install it as before. The app then writes `/dev_hdd0/data/multiplex/log.txt`, anew at every start. Fetch it after the problem with an FTP client, from any homebrew FTP server on the console, or copy it to a stick with a homebrew file manager.

`MPX_NET ready=1` means that the network is up, and `MPX_PLEX pin_request=0` that the app reached plex.tv.

To report a problem, send the log, the console's system software version, and a photo of the television. The log holds no token. It does show your server's ID and the sign-in code, which stops working once used. Do not send the other files of that folder: they are your sign-in. Install the normal build again afterwards, since the log keeps growing.

## For engineers

| What      | How                                                                                                               |
| --------- | ----------------------------------------------------------------------------------------------------------------- |
| Picture   | 1280x720 or 1920x1080                                                                                             |
| Memory    | 256 MiB, and 256 MiB on the RSX                                                                                   |
| Toolchain | PSL1GHT (`powerpc64-ps3-elf-gcc`) and `sys_net`, in the `multiplex-ps3dev` image, pinned by digest and `PINS.env` |
| Network   | `netInitialize`                                                                                                   |
| Sign-in   | `/dev_hdd0/data/multiplex`. If it cannot be written, until power-off                                              |
| Emulator  | RPCS3 (`scripts/smoke-rpcs3.sh`)                                                                                  |
| Not used  | Drawing on the RSX, decoding on the SPUs                                                                          |

- Mbed TLS 3.6.3 and a minimal LGPL FFmpeg 7.1.1 (H.264, MPEG-2 and AAC) are on by default, with AltiVec decoding.
- **Randomness** comes from the system's generator (syscall 865), and frame times from the timebase.
- **Drawing**: the PPU draws in main memory and copies the frame to the RSX. Sound has its own thread.
- **In RPCS3**, against the local Plex emulator: 60 frames a second while browsing, and 720p H.264 at 24 fps with every picture shown, with the controls up or hidden, and unbroken sound (its output is muted).
- **Films start at 480p** (`MPX_CONSOLE_STEADY_HEIGHT`), because RPCS3 does not run at the speed of a real Cell. 720p can be picked.

### Video

The PS3 decodes and draws on one thread of the PPU. Estimated the same way, with its own FFmpeg settings and 5 seconds of the same film, in milliseconds a picture:

| Quality          | Average | One picture in 20 takes over | Slowest |
| ---------------- | ------- | ---------------------------- | ------- |
| 720p at 4 Mbps   | 35      | 57                           | 70      |
| 720p at 2 Mbps   | 28      | 44                           | 60      |
| 480p at 1.5 Mbps | 14      | 25                           | 36      |

Drawing adds about 11 ms, or 17 with the controls showing, and a picture of a 24 fps film lasts 41.7 ms. 720p at 4 Mbps does not fit, 720p at 2 Mbps only just, and 480p does with time to spare. That is why films start at 480p. RPCS3 is no guide here: on a desktop computer it decodes 720p at 4 Mbps in 12 ms a picture.

[ENGINEERING.md](../ENGINEERING.md) has what all consoles share.
