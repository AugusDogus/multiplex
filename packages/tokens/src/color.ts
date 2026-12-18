/** sRGB color with straight (non-premultiplied) alpha. Channels are 0..1. */
export type Color = {
  readonly r: number;
  readonly g: number;
  readonly b: number;
  readonly alpha: number;
};

/** 8-bit quantized channels, 0..255. This is what actually reaches a framebuffer. */
type Rgba8 = { readonly r: number; readonly g: number; readonly b: number; readonly a: number };

const to8 = (channel: number): number => Math.round(Math.min(1, Math.max(0, channel)) * 255);

const hex2 = (n: number): string => n.toString(16).padStart(2, "0");

const linearize = (channel8: number): number => {
  const c = channel8 / 255;
  return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
};

const toRgba8 = (color: Color): Rgba8 => ({
  r: to8(color.r),
  g: to8(color.g),
  b: to8(color.b),
  a: to8(color.alpha),
});

const fromRgba8 = (c: Rgba8): Color => ({
  r: c.r / 255,
  g: c.g / 255,
  b: c.b / 255,
  alpha: c.a / 255,
});

/** Source-over composite of `top` onto an opaque `bottom`, quantized to 8 bits per channel. */
const over = (top: Color, bottom: Color): Color => {
  const t = toRgba8(top);
  const b = toRgba8(bottom);
  const a = t.a / 255;
  const mix = (x: number, y: number): number => Math.round(x * a + y * (1 - a));
  return fromRgba8({ r: mix(t.r, b.r), g: mix(t.g, b.g), b: mix(t.b, b.b), a: 255 });
};

/** WCAG 2.x relative luminance of the 8-bit quantized color (alpha ignored). */
const luminance = (color: Color): number => {
  const c = toRgba8(color);
  return 0.2126 * linearize(c.r) + 0.7152 * linearize(c.g) + 0.0722 * linearize(c.b);
};

/** RGB565 packed as `rrrrrggggggbbbbb`. Alpha is dropped; composite first when translucent. */
const rescale = (channel8: number, max: number): number => Math.floor((channel8 * max + 127) / 255);

const toRgb565 = (color: Color): number => {
  const c = toRgba8(color);
  return (rescale(c.r, 31) << 11) | (rescale(c.g, 63) << 5) | rescale(c.b, 31);
};

const fromRgb565 = (packed: number): Color => {
  const r5 = (packed >> 11) & 0x1f;
  const g6 = (packed >> 5) & 0x3f;
  const b5 = packed & 0x1f;
  return fromRgba8({
    r: Math.round((r5 * 255) / 31),
    g: Math.round((g6 * 255) / 63),
    b: Math.round((b5 * 255) / 31),
    a: 255,
  });
};

export const Color = {
  toRgba8,
  over,
  luminance,
  toRgb565,
  fromRgb565,

  /** WCAG contrast ratio of `fg` composited over opaque `bg`. */
  contrast: (fg: Color, bg: Color): number => {
    const a = luminance(over(fg, bg));
    const b = luminance(bg);
    return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
  },

  /** Packed `0xRRGGBBAA`. */
  toRgba8Packed: (color: Color): number => {
    const c = toRgba8(color);
    return ((c.r << 24) | (c.g << 16) | (c.b << 8) | c.a) >>> 0;
  },

  /** `#rrggbb`, or `#rrggbbaa` when translucent. */
  toHex: (color: Color): string => {
    const c = toRgba8(color);
    return `#${hex2(c.r)}${hex2(c.g)}${hex2(c.b)}${c.a === 255 ? "" : hex2(c.a)}`;
  },

  isOpaque: (color: Color): boolean => toRgba8(color).a === 255,
} as const;
