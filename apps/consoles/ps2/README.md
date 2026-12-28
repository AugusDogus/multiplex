# PlayStation 2

## Put it on your own PS2

You need a PS2 that already runs homebrew through [wLaunchELF](https://github.com/ps2homebrew/wLaunchELF). Setting that up is not covered here. You also need:

- a network connection by cable: a slim PS2 has the socket built in, an older one needs the network adapter. Your router has to hand out addresses (DHCP), which almost all do;
- a USB stick formatted as FAT32;
- if you want to stay signed in, a memory card with 38 KB free. The app never formats one.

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
