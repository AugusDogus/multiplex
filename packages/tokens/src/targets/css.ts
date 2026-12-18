import { Color } from "../color.ts";
import { type Multiplex, type Palette, TIERS, TYPE_ROLES, type Tier, safeRect } from "../schema.ts";
import {
  GENERATED_NOTICE,
  kebab,
  paletteEntries,
  primitiveAspects,
  primitiveScalars,
} from "./shared.ts";

const unitFor = (name: string): string =>
  name.endsWith("Px") ? "px" : name.endsWith("Ms") ? "ms" : "";
const stripUnit = (name: string): string => name.replace(/(Px|Ms)$/, "");

const colorDecls = (p: Palette): ReadonlyArray<string> =>
  paletteEntries(p).map(([name, c]) => `  --mpx-color-${kebab(name)}: ${Color.toHex(c)};`);

const tierDecls = (m: Multiplex, tier: Tier): ReadonlyArray<string> => {
  const caps = m.tier[tier];
  const safe = safeRect(caps);
  return [
    `  --mpx-min-text: ${m.typography.minTextPx[tier]}px;`,
    `  --mpx-font-weight: ${m.typography.weight[tier]};`,
    `  --mpx-safe-inset-x: ${safe.x}px;`,
    `  --mpx-safe-inset-y: ${safe.y}px;`,
    `  --mpx-min-stroke: ${caps.minStrokePx}px;`,
    `  --mpx-poster-width: ${caps.posterWidth}px;`,
    `  --mpx-poster-height: ${caps.posterHeight}px;`,
    `  --mpx-poster-gap: ${caps.posterGapPx}px;`,
    `  --mpx-posters-per-shelf: ${caps.postersPerShelf};`,
  ];
};

/** Light palette is Tier 1 only: applies when no tier is set or tier1 is set explicitly. */
const TIER1 = `:is(:not([data-mpx-tier]), [data-mpx-tier="tier1"])`;

const fontList = (families: ReadonlyArray<string>): string =>
  families.map((f) => (/^[a-z-]+$/.test(f) ? f : `"${f}"`)).join(", ");

export const emitCss = (m: Multiplex): string => {
  const [x1, y1, x2, y2] = m.motion.eased.easing;
  const root = [
    "  color-scheme: dark;",
    ...colorDecls(m.color.dark),
    `  --mpx-font-display: ${fontList(m.typography.fontFamily.display)};`,
    `  --mpx-font-text: ${fontList(m.typography.fontFamily.text)};`,
    ...TYPE_ROLES.map(
      (role) =>
        `  --mpx-font-size-${role}: max(${m.typography.sizeVh[role]}vh, var(--mpx-min-text));`,
    ),
    `  --mpx-focus-scale: ${m.focus.scale};`,
    `  --mpx-focus-hover-scale: ${m.focus.hoverScale};`,
    `  --mpx-focus-outline-width: max(${m.focus.outlineWidthPx}px, var(--mpx-min-stroke));`,
    `  --mpx-focus-outline-color: ${Color.toHex(m.focus.outlineColor)};`,
    `  --mpx-focus-glow-radius: ${m.focus.glowRadiusPx}px;`,
    `  --mpx-focus-glow-color: ${Color.toHex(m.focus.glowColor)};`,
    `  --mpx-spring-response: ${m.motion.spring.response};`,
    `  --mpx-spring-damping: ${m.motion.spring.damping};`,
    `  --mpx-duration-lift: ${m.motion.eased.liftMs}ms;`,
    `  --mpx-duration-sheet: ${m.motion.eased.sheetMs}ms;`,
    `  --mpx-ease: cubic-bezier(${x1}, ${y1}, ${x2}, ${y2});`,
    ...primitiveScalars(m).map(
      ([name, value]) => `  --mpx-${kebab(stripUnit(name))}: ${value}${unitFor(name)};`,
    ),
    ...primitiveAspects(m).map(([name, a]) => `  --mpx-${kebab(name)}-aspect: ${a.w} / ${a.h};`),
    ...tierDecls(m, "tier1"),
  ];
  const light = colorDecls(m.color.light);
  return [
    `/* ${GENERATED_NOTICE} */`,
    "",
    ":root {",
    ...root,
    "}",
    "",
    "@media (prefers-color-scheme: light) {",
    `  :root${TIER1}:not([data-mpx-theme="dark"]) {`,
    "    color-scheme: light;",
    ...light.map((l) => `  ${l}`),
    "  }",
    "}",
    "",
    `:root${TIER1}[data-mpx-theme="light"] {`,
    "  color-scheme: light;",
    ...light,
    "}",
    ...TIERS.map(
      (tier) => `\n:root[data-mpx-tier="${tier}"] {\n${tierDecls(m, tier).join("\n")}\n}`,
    ),
    "",
  ].join("\n");
};
