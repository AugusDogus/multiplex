export type Volume = { readonly level: number; readonly muted: boolean };

/** One notch of a mouse wheel turns the volume by a tenth. */
const notch = { level: 0.1, pixels: 100 } as const;

/** One press of a volume key. */
const step = 0.1;

/** The level after `change`, which a muted player counts from 0. */
function changed(volume: Volume, change: number) {
  const level = (volume.muted ? 0 : volume.level) + change;
  // Steps of a tenth must land on 0 and 1, not beside them.
  return Math.round(Math.max(0, Math.min(1, level)) * 1000) / 1000;
}

export const Volume = {
  /** The level that sound comes back at when it was turned down to nothing. */
  unmuted: 0.5,

  /** The level after a press of a volume key. */
  stepped: (volume: Volume, way: "Up" | "Down"): number =>
    changed(volume, way === "Up" ? step : -step),

  /** The level after turning a wheel over the picture: up is louder, and a muted player starts at 0. */
  scrolled: (volume: Volume, wheel: Pick<WheelEvent, "deltaY" | "deltaMode">): number => {
    // Some browsers count lines or pages instead of pixels; each event is then one notch.
    const notches = wheel.deltaMode === 0 ? wheel.deltaY / notch.pixels : Math.sign(wheel.deltaY);
    return changed(volume, -Math.max(-1, Math.min(1, notches)) * notch.level);
  },
} as const;
