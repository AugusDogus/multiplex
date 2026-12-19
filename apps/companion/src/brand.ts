import tokens from "../../../spec/tokens/multiplex.tokens.json";

/** Path of the Multiplex looped-square `⌘` mark in a 24x24 viewBox. Mirrors apps/web MultiplexLogo. */
export const logoPath = "M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3";

const dark = tokens.color.dark;
const type = tokens.typography;

/** Dark monochrome palette and type scale, resolved at build time from the DTCG token source. */
export const brand = {
  canvas: dark.canvas.$value.hex,
  accent: dark.accent.base.$value.hex,
  text: dark.text.primary.$value.hex,
  secondaryOpacity: dark.text.secondary.$value.alpha,
  fontDisplay: type.fontFamily.display.$value.join(", "),
  fontText: type.fontFamily.text.$value.join(", "),
  sizeVh: {
    display: type.sizeVh.display.$value,
    title: type.sizeVh.title.$value,
    body: type.sizeVh.body.$value,
  },
} as const;
