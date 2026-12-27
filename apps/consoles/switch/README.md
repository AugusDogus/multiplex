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
