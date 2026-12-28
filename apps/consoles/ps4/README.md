# PlayStation 4

## Put it on your own PS4

You need a PS4 that already runs homebrew and can install homebrew packages, for example with GoldHEN. Setting that up is not covered here. You also need a USB stick formatted as exFAT or FAT32.

1. Build it on a computer with Podman, from the root of this repository:

   ```sh
   make -C apps/consoles/ps4 podman-build
   ```

   This makes `apps/consoles/ps4/build/multiplex.pkg`.

2. Copy `multiplex.pkg` to the top folder of the USB stick, and eject the stick properly.

3. Put the stick in the console, enable homebrew as you normally do, then open Settings, Debug Settings, Game, Package Installer, and choose `multiplex.pkg`.

4. Start Multiplex from the home screen. The console needs a connection to the internet.

5. A code appears. Enter it at [plex.tv/link](https://plex.tv/link) on a phone or computer.

To update, delete the app and install the new package. Your sign-in stays, in the folder `/data/multiplex`. Delete that folder to remove it.

### What to expect

It has been tried in the shadPS4 emulator, never on a real PS4. The package itself has only been checked with the tool that makes it, so whether a console installs it is the first thing to find out.

- Cross confirms, Circle goes back, Square plays and pauses, Options opens the options, and L1 and R1 skip.
- Films start at 720p. 1080p can be picked in the player's settings. Whether the console keeps up with it is not known.
- If it says that it is offline, check the console's network settings and its clock. A wrong date makes secure connections fail.

### Collect a log

Build with

```sh
make -C apps/consoles/ps4 podman-build MPX_LOG=1
```

and install it as before. The app then writes `/data/multiplex/log.txt`, anew at every start. Fetch it after the problem with an FTP client from a homebrew FTP server on the console. GoldHEN has one on port 2121.

If the app never opens, or closes at once, that file may be missing. Then collect the system's own log, which GoldHEN offers on port 3232. Run this on a computer in the same network, and start the app while it runs:

```sh
nc <PS4 address> 3232 | tee klog-ps4.log
```

`MPX_HAL init=` with any number means that the display could not be opened. `MPX_NET ready=1` means that the network is up, and `MPX_PLEX pin_request=0` that the app reached plex.tv.

To report a problem, send the logs, the console's system software version, and a photo of the television. The app's log holds no token. It does show your server's ID and the sign-in code, which stops working once used. Do not send the other files of that folder: they are your sign-in. Install the normal build again afterwards, since the log keeps growing.
