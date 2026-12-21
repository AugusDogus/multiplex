import { js } from "@anomaly/tear/host/js";

type Emulator = { readonly stop: () => Promise<void> };

/**
 * The real `@multiplex/emulate` server (plex.tv, PMS, Watch Together and SyncPlay on one origin),
 * imported after tear's hooks so its `Bun.serve`, WebSocket handlers and room ticks run through
 * tear's switch and clock. It keeps its state private, so it has no snapshot.
 */
export const emulatorHost = js<Emulator>({
  async start() {
    const { startEmulator } = await import("../../../emulate/src/index");
    return startEmulator();
  },
  stop: (emulator) => emulator.stop(),
});
