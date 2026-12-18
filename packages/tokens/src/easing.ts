/** CSS-style cubic-bezier control points `[x1, y1, x2, y2]`, with x1 and x2 in 0..1. */
export type CubicBezier = readonly [number, number, number, number];

const bezier = (p1: number, p2: number, s: number): number => {
  const inv = 1 - s;
  return 3 * p1 * inv * inv * s + 3 * p2 * inv * s * s + s * s * s;
};

/**
 * Eased progress at time `t` (0..1). x(s) is monotonic when x1, x2 are in 0..1, so plain
 * bisection is exact to float precision and fully deterministic across runtimes.
 */
const evaluate = (curve: CubicBezier, t: number): number => {
  const [x1, y1, x2, y2] = curve;
  if (t <= 0) return 0;
  if (t >= 1) return 1;
  let lo = 0;
  let hi = 1;
  for (let i = 0; i < 64; i++) {
    const mid = (lo + hi) / 2;
    if (bezier(x1, x2, mid) < t) lo = mid;
    else hi = mid;
  }
  return bezier(y1, y2, (lo + hi) / 2);
};

export const LUT_SIZE = 256;
export const LUT_MAX = 65535;

export const Easing = {
  evaluate,

  /** `LUT_SIZE` samples at t = i / (LUT_SIZE - 1), quantized to unsigned 16-bit fixed point. */
  lut: (curve: CubicBezier): ReadonlyArray<number> =>
    Array.from({ length: LUT_SIZE }, (_, i) =>
      Math.round(Math.min(1, Math.max(0, evaluate(curve, i / (LUT_SIZE - 1)))) * LUT_MAX),
    ),

  /** Spring stiffness for unit mass from SwiftUI-style `response` (seconds): (2π / response)². */
  springStiffness: (response: number): number => ((2 * Math.PI) / response) ** 2,
} as const;
