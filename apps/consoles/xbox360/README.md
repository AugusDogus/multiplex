# Xbox 360

`make -C apps/consoles/xbox360 podman-build` makes `build/multiplex.elf32`, a bare-metal program for [libxenon](https://github.com/Free60Project/libxenon), the open toolchain. No Microsoft code is used. The first build also compiles GCC, which took 50 minutes with four jobs on a busy computer; podman keeps it. The libxenon commit and the compiler sources are pinned in `Containerfile`.

## Running it

- **A console** needs an RGH or JTAG modification, whose loader, XeLL, starts `multiplex.elf32` from a USB drive or over TFTP. Not tried yet.
- **[Xenon](https://github.com/xenon-emu/xenon)** (commit `0284bbe`) emulates the bare hardware, and with `ElfLoader = true` and `UARTSystem = "print"` it starts this program without any file from a console. The program loads, prints `Xenos GPU ID=5841` and `Detected Corona motherboard!` on the serial port, and stops there, before there is a picture. That is the emulator's fault: a 20-line libxenon program that only calls `xenos_init()` stops at the same place. Both wait in `udelay()` for the processor's clock register, which stands still. Microsoft's boot code starts that clock through the system-on-chip register `0x611A0`, and Xenon's ELF loader runs the program without that code or the write.

  With `timeBaseActive` set at the end of `XenonCPU::LoadElf()` in a private copy, this program gets through the video set-up (`Video Mode: HDMI 720p`, a 1280x720 framebuffer) and USB, and then waits at `Reinit PHY...` for the emulated network chip. Two more changes were needed to get that far: `RootBus.cpp` crashes on the first PCI read without a flash device, and `Base::SystemPause()` waits for a key when a console file is missing. No picture was seen.

- **Xenia** cannot start it. It stands in for Microsoft's kernel and runs XEX programs written for that, while a libxenon program talks to the hardware itself.

## Status

- The network goes through `x360_sockets.c`, because libxenon builds lwIP without sockets or DNS. `tests/test-host.sh` runs it on the host against a pretend lwIP. Names are looked up through the router.
- The default build has no TLS, so it reaches servers over `http://` only and cannot sign in at plex.tv.
- The interface is drawn on one CPU core, only where it changed. There is no video or audio decoder.
- Sign-ins last until power-off.
