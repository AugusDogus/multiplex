export type Volume = { readonly level: number; readonly muted: boolean };

/** One notch of a mouse wheel turns the volume by a tenth. */
const notch = { level: 0.1, pixels: 100 } as const;

export const Volume = {
  /** The level after turning a wheel over the picture: up is louder, and a muted player starts at 0. */
  scrolled: (volume: Volume, wheel: Pick<WheelEvent, "deltaY" | "deltaMode">): number => {
    // Some browsers count lines or pages instead of pixels; each event is then one notch.
    const notches = wheel.deltaMode === 0 ? wheel.deltaY / notch.pixels : Math.sign(wheel.deltaY);
    const change = -Math.max(-1, Math.min(1, notches)) * notch.level;
    const level = (volume.muted ? 0 : volume.level) + change;
    // Steps of a tenth must land on 0 and 1, not beside them.
    return Math.round(Math.max(0, Math.min(1, level)) * 1000) / 1000;
  },
} as const;
