# PlayStation 5 Target (`ps5-payload-dev/sdk` + PS4 Backcompat Note)

## Native PS5 Payload (`ps5-payload-dev/sdk`)

- Targets FreeBSD POSIX + `libSceVideodec2` (hardware HEVC / VP9 / AV1 decode up to 4K60 HDR10).
- Renders Multiplex Tier 2 (`1920x1080` logical UI composited over 4K60 HDR10 video planes) using `packages/mpx-core`.
- Deploy over LAN to a PS5 running `elfldr` via `nc <PS5_IP> 9021 < build/multiplex-ps5.elf`.

## PS4 Backward Compatibility Alternative

- On PS5 consoles where native PS5 payloads are unavailable, the OpenOrbis PS4 package from `apps/consoles/ps4/` (`eboot.bin` packaged as fPKG) also runs natively under PS5's PS4 backward-compatibility layer at 1080p60 with `libSceVideodec` H.264/HEVC decoding.
