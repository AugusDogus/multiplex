# Xbox 360 Target (`libxenon` vs Xenia XEX)

## Clean-Room Build (`libxenon` / XeLL)

- Uses the open-source Free60 `libxenon` toolchain (`xenon-gcc`, Xenos `xe` GPU, lwIP, Mbed TLS 3.6.7).
- Outputs a bare-metal `multiplex-xbox360.elf32` executable launched via XeLL Reloaded on RGH/JTAG consoles.
- Zero proprietary Microsoft XDK code or headers are used anywhere in this repository.

## Why Xenia Cannot Directly Boot `libxenon` ELFs

- **Xenia** emulates the Xbox 360 retail kernel (Xboxkrnl / XAM) and loads encrypted/PE-wrapped **XEX** executables linked against proprietary XDK libraries.
- **`libxenon` ELFs** run bare-metal directly on Xenon hardware under XeLL without Xboxkrnl, so Xenia cannot boot them directly.
- Hardware proof for Xbox 360 therefore runs on real RGH/JTAG hardware (XeLL + serial/LAN telemetry) while automated CI validates the Xenos HAL contract and `mpx-core` Tier 3 (`1280x720`) drawlist on Linux.
