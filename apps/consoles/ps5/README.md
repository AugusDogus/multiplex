# PlayStation 5 Target (`ps5-payload-dev/sdk` + PS4 Backcompat Note)

## Native PS5 Payload (`ps5-payload-dev/sdk`)

- `make -C apps/consoles/ps5 podman-build` builds the image and `build/multiplex.elf`. The image holds the SDK (v0.50), Mbed TLS 3.6.3 and a minimal LGPL FFmpeg 7.1.1, each pinned by checksum.
- H.264, MPEG-2 and AAC are decoded on the CPU, up to 1080p. `libSceVideodec2`, HEVC and HDR are not used yet.
- Mbed TLS takes its entropy from `libSceRandom` (`mbedtls_hardware_poll` in `ps5_hal.c`), since a payload cannot rely on `/dev/urandom`.
- Deploy over LAN to a PS5 running `elfldr` via `nc <PS5_IP> 9021 < build/multiplex.elf`.
- Never run on a PS5 or in an emulator. SharpEmu 0.0.10 runs homebrew without firmware, but only as a PS5 executable (type `0xFE10`, FreeBSD OSABI) in a fake SELF. This build is an `elfldr` payload, which it refuses.

## PS4 Backward Compatibility Alternative

- On PS5 consoles where native PS5 payloads are unavailable, the OpenOrbis PS4 package from `apps/consoles/ps4/` (`eboot.bin` packaged as fPKG) targets the PS4 backward-compatibility layer.
