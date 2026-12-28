# Multiplex on game consoles

Multiplex has an app for old and new consoles, from the Dreamcast to the Xbox One. It shows your Plex library on the television, plays films, shows, Live TV, music and photos, and joins Watch Together rooms. It signs in with a code, like Plex on a TV, and talks to Plex directly.

Version 1's GameCube app ran on a real GameCube. These apps are new code, and **have only run in emulators so far**. The [status table](../../docs/status.md#apps) says how far each one is, and what video it plays. PlayStation 5 and Xbox 360 are experiments that cannot be used yet.

So if you have one of these consoles, trying it tells us more than anything else can.

## What you need

- A console that can already start homebrew. Setting that up is not covered here. The Xbox One needs no homebrew, only Microsoft's own Developer Mode.
- A way to put a file on it, as its page says.
- A network connection, and a clock that is set. A wrong date makes secure connections fail.
- A computer with [Podman](https://podman.io) to build the app, as there is nothing to download yet. The first build fetches and compiles a lot, so it takes a while. The Xbox One app is the exception: GitHub builds it, and its page says where to get it.

## Your console

| Console                    | How to try it                                                  |
| -------------------------- | -------------------------------------------------------------- |
| Dreamcast                  | [With a burned disc or `dc-load`](dreamcast/README.md)         |
| GameCube                   | [As a `.dol` file, with a network adapter](gamecube/README.md) |
| Wii                        | [In the Homebrew Channel](wii/README.md)                       |
| PlayStation 2              | [From a USB stick with wLaunchELF](ps2/README.md)              |
| Xbox (2001)                | [From its hard disk](xbox/README.md)                           |
| PlayStation 3              | [As a package on a USB stick](ps3/README.md)                   |
| Nintendo Switch            | [In the Homebrew Menu](switch/README.md)                       |
| PlayStation 4              | [As a package on a USB stick](ps4/README.md)                   |
| Xbox One, One S and One X  | [In Developer Mode](xbox-one/README.md)                        |
| PlayStation 5 (experiment) | [Over the network](ps5/README.md)                              |
| Xbox 360 (experiment)      | [What works and what does not](xbox360/README.md)              |

## What to tell us

[Open an issue](https://github.com/AugusDogus/multiplex/issues/new/choose) with the console, how you started the app, and how far it got: did a code appear, does Home move smoothly, does a film play without stuttering? A photo of the television helps. The console's page says how to get a log and what is in it.

## Not on consoles

- Downloads.
- 4K and HDR.
- Hebrew, Arabic, Thai and the scripts of India: a box stands in for each letter.

## Working on the apps

[ENGINEERING.md](ENGINEERING.md) describes what the consoles share: the code, the interface, networking, playback, tests and licenses. What only concerns one console is on that console's page.
