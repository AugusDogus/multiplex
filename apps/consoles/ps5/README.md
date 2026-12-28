# PlayStation 5

**This is an experiment.** In an emulator it has shown Home with its built-in examples and has not reached a server. It has never run on a PS5.

## The app

It is a payload made with [`ps5-payload-dev/sdk`](https://github.com/ps5-payload-dev/sdk).

- `make -C apps/consoles/ps5 podman-build` builds the image and `build/multiplex.elf`. The image holds the SDK (v0.50), Mbed TLS 3.6.3 and a minimal LGPL FFmpeg 7.1.1, each pinned by checksum.
- H.264, MPEG-2 and AAC are decoded on the CPU, up to 1080p. `libSceVideodec2`, HEVC and HDR are not used yet.
- Mbed TLS takes its entropy from `libSceRandom` (`mbedtls_hardware_poll` in `ps5_hal.c`), since a payload cannot rely on `/dev/urandom`.
- It has run in KytyPS5, an emulator, as a test title: Home with the offline demo, 1080p at 60 frames a second (see [In an emulator](#in-an-emulator)). It has not reached a server there. It has never run on a PS5.

### On a PS5

You need your own console that already runs homebrew, with [`elfldr`](https://github.com/ps5-payload-dev/elfldr) (v0.28 was current when this was written) waiting on port 9021. The computer and the console must be on the same network.

1. Build it, from the root of this repository:

   ```sh
   make -C apps/consoles/ps5 podman-build
   ```

2. Close any running game. Send the app, and keep what it prints:

   ```sh
   nc <PS5 address> 9021 < apps/consoles/ps5/build/multiplex.elf | tee multiplex-ps5.log
   ```

   Leave out `-q0`: with it `nc` hangs up, and the log is lost. The app runs until you close it on the console.

3. Expect a sign-in code on the television within a few seconds. `MPX_PLEX pin_request=0` in the log means that the app reached plex.tv.

Try, in this order: sign in, move around Home, open a title, play it, show the controls, skip with R1, pause, leave with Circle.

To report a problem, send `multiplex-ps5.log`, the console's system software version, and a photo of the television. The log holds no token. It does show your server's ID and the sign-in code, which stops working once used. If the app never prints a line, or the console closes it, send the system's log as well. Load [`klogsrv`](https://github.com/ps5-payload-dev/klogsrv) the same way, then repeat step 2 while this runs in a second terminal:

```sh
nc <PS5 address> 3232 | tee klog-ps5.log
```

| In the log                     | Means                                                              |
| ------------------------------ | ------------------------------------------------------------------ |
| `MPX_HAL init=14`              | The display could not be opened. Close the running game and retry. |
| `MPX_TLS init=` not 0          | HTTPS did not start, so signing in cannot work.                    |
| `MPX_PLEX pin_request=` not 0  | plex.tv could not be reached. Check the console's network.         |
| `MPX_PERF ... "frameTimeUs":N` | Microseconds a frame took. 16,700 is 60 a second.                  |

### In an emulator

KytyPS5, shadPS5 and SharpEmu start PS5 titles, not `elfldr` payloads. [ps5-native-app-boilerplate](https://github.com/BlackBearRevived/ps5-native-app-boilerplate) turns this build's objects into a title. That is a GPL-3.0 tool and is not part of this repository.

| Emulator                     | Result                                                                                                                                                                          |
| ---------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| KytyPS5 2026-12-04 (d3e3251) | Runs, once its missing or broken C library functions are linked in: `malloc`, `getenv`, `getaddrinfo`, `strspn`, `strcspn`, `memchr`. HTTPS starts, but no connection was made. |
| shadPS5 2026-12-27 (a7011e4) | Starts this app and opens its sound output, then stops, because the emulator has no `malloc` yet.                                                                               |
| SharpEmu 0.0.10              | Not tried with a title.                                                                                                                                                         |
| RPCSX                        | Not tried. Its only release is from November 2023.                                                                                                                              |

## The PS4 app instead

Where a PS5 cannot run native payloads, the package from [`apps/consoles/ps4`](../ps4/README.md) is meant for its PS4 mode. That has not been tried.

## For engineers

| What      | How                                                                                          |
| --------- | -------------------------------------------------------------------------------------------- |
| Picture   | 1920x1080                                                                                    |
| Memory    | 16 GiB, of which the app plans for 4                                                         |
| Toolchain | `ps5-payload-dev/sdk`, in the `multiplex-ps5sdk` image, with Mbed TLS 3.6.3 and FFmpeg 7.1.1 |
| Network   | The sockets of the process that loads it, so nothing to start                                |
| Sign-in   | `/data/multiplex`. If it cannot be written, until the app closes                             |
| Not used  | Drawing on the graphics chip, `libSceVideodec2`, HDR                                         |

[ENGINEERING.md](../ENGINEERING.md) has what all consoles share.
