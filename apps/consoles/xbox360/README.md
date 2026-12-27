# Xbox 360

`make -C apps/consoles/xbox360 podman-build` makes `build/multiplex.elf32`, a bare-metal program for [libxenon](https://github.com/Free60Project/libxenon), the open toolchain. No Microsoft code is used. The first build also compiles GCC, which took 50 minutes with four jobs on a busy computer; podman keeps it. The libxenon commit and the compiler sources are pinned in `Containerfile`.

## Running it

- **A console** needs an RGH or JTAG modification, whose loader, XeLL, starts `multiplex.elf32` from a USB drive or over TFTP. Not tried yet.
- **[Xenon](https://github.com/xenon-emu/xenon)** (commit `0284bbe`) emulates the bare hardware, and with `ElfLoader = true` and `UARTSystem = "print"` it starts this program without any file from a console. The program loads, runs, and prints `Xenos GPU ID=5841` and `Detected Corona motherboard!` on the serial port. Then it waits inside libxenon's `xenos_init()`, so there is no picture. Xenon's `RootBus.cpp` first needs a check for a missing flash device, or it crashes on the first PCI read, and its own start-up often stalls before the program loads.
- **Xenia** cannot start it. It stands in for Microsoft's kernel and runs XEX programs written for that, while a libxenon program talks to the hardware itself.

## Status

- The network goes through `x360_sockets.c`, because libxenon builds lwIP without sockets or DNS. `tests/test-host.sh` runs it on the host against a pretend lwIP. Names are looked up through the router.
- The default build has no TLS, so it reaches servers over `http://` only and cannot sign in at plex.tv.
- The interface is drawn on one CPU core, only where it changed. There is no video or audio decoder.
- Sign-ins last until power-off.
