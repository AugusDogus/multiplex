# GameCube and Wii: what they share

Both apps are built from this folder by `gx.mk`, in the `multiplex-devkitppc` image from `Containerfile` (devkitPPC and its own libogc 3.1.0). `gamecube/` and `wii/` only add their machine flags.

- **Drawing**: the graphics chip draws the interface as GX quads.
- **Video**: the queued decoder all consoles share (`shared/mpx_media_decoder.c`) on FFmpeg 7.1.1. The server is asked for at most 320x240 at 500 kbps. In Dolphin a film shows 23 of its 24 pictures a second on both ([all consoles](../ENGINEERING.md#video-speed)). Eight TEV stages turn a picture into BT.601 colors on the graphics chip.
- **Sound**: the 48 kHz DMA ring of the audio interface.
- **HTTPS**: Mbed TLS 3.6.3 for `https://` and for Watch Together over `wss://`. `mbedtls_gx_config.h` is a small client profile: TLS 1.2, X.509 with the roots found through a callback, no file system and no server code. The roots are the shared ones in `packages/mpx-core/include/mpx_ca_bundle.h`; `gx_ca_bundle.h` only adds a test CA.
- **Randomness**: CTR_DRBG, fed by the jitter between the processor's clock and the picture's scanlines. If the jitter looks stuck, HTTPS does not start.

## Network patches

`patches/` has 19 patches: 13 for libogc2 (the DOL-015 Broadband Adapter and lwIP), 1 for Dolphin's TAP adapter, and 5 for `passt` with small TCP windows. They come from version 1 (commit `bc1438dd`, tag `archive/v1-legacy`), where they were worked out on a real GameCube and in Dolphin. **The build applies none of them**: it links libogc as devkitPro ships it, but for the adapter's driver. For a real adapter version 1 used only two, the window of one packet, which that libogc has anyway, and a shorter wait for the link.

`patches/libogc-start-bba-without-network.patch` is the one the build applies, to the driver of the GameCube's adapter. That waited without an end for a packet to be reported as sent. Where that never came, as on a network that is not up yet in Dolphin, DHCP was never asked again. It now gives the packet up after a second. It also waits for the link without holding up the app or the memory card, and can be started over as often as it takes.

**Keep the TCP window at one packet.** On a real adapter a larger one timed out (`git show bc1438dd:apps/gamecube/PROGRESS.md`). Dolphin's built-in adapter sends such a console only 4 KB a second, so the smoke test puts the GameCube's adapter on a TAP interface (made by `pasta`) instead.

## Tests

`make -C apps/consoles/gamecube smoke` and `make -C apps/consoles/wii smoke` play through the app in Dolphin 2609. [What they do and their options](../ENGINEERING.md#in-console-emulators).
