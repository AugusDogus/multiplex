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
