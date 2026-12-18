import { Color } from "../color.ts";
import { Easing, LUT_SIZE } from "../easing.ts";
import { type Multiplex, TYPE_ROLES, type Tier, resolvedTextPx, safeRect } from "../schema.ts";
import {
  GENERATED_NOTICE,
  hex,
  int,
  paletteEntries,
  primitiveAspects,
  primitiveScalars,
  screaming,
} from "./shared.ts";

/** Console tiers. Tier 1 (phone/web/desktop) never runs the C11 core. */
const C_TIERS = ["tier2", "tier3", "tier4"] as const satisfies ReadonlyArray<Tier>;

const q16 = (n: number): string => `UINT32_C(${Math.round(n * 65536)})`;

const define = (name: string, value: string): string => `#define ${name.padEnd(44)} ${value}`;

const chunk = <T>(xs: ReadonlyArray<T>, size: number): ReadonlyArray<ReadonlyArray<T>> =>
  Array.from({ length: Math.ceil(xs.length / size) }, (_, i) =>
    xs.slice(i * size, i * size + size),
  );

const tierBlock = (m: Multiplex, tier: Tier): string => {
  const c = m.tier[tier];
  const s = safeRect(c);
  const T = `MPX_${screaming(tier)}`;
  const flags = [
    c.blur ? "MPX_CAP_BLUR" : "",
    c.alphaLayers ? "MPX_CAP_ALPHA_LAYERS" : "",
    c.springs ? "MPX_CAP_SPRINGS" : "",
    c.shadows ? "MPX_CAP_SHADOWS" : "",
  ].filter((f) => f !== "");
  const halfPosters = c.postersPerShelf * 2;
  return [
    `/* ${tier}: ${c.logicalWidth}x${c.logicalHeight}, ${c.safeAreaPct}% safe area */`,
    define(`${T}_LOGICAL_W`, `${int(c.logicalWidth)}u`),
    define(`${T}_LOGICAL_H`, `${int(c.logicalHeight)}u`),
    define(`${T}_SAFE_X`, `${int(s.x)}u`),
    define(`${T}_SAFE_Y`, `${int(s.y)}u`),
    define(`${T}_SAFE_W`, `${int(s.w)}u`),
    define(`${T}_SAFE_H`, `${int(s.h)}u`),
    define(`${T}_POSTER_W`, `${int(c.posterWidth)}u`),
    define(`${T}_POSTER_H`, `${int(c.posterHeight)}u`),
    define(`${T}_POSTER_GAP`, `${int(c.posterGapPx)}u`),
    define(`${T}_POSTERS_PER_SHELF_X2`, `${int(halfPosters)}u`),
    define(`${T}_MIN_STROKE_PX`, `${int(c.minStrokePx)}u`),
    define(`${T}_MAX_TEX_KB`, `${int(c.maxTexKb)}u`),
    define(`${T}_CAPS`, flags.length === 0 ? "0u" : `(${flags.join(" | ")})`),
    define(`${T}_FONT_WEIGHT`, `${int(m.typography.weight[tier])}u`),
    ...TYPE_ROLES.map((r) =>
      define(`${T}_FONT_PX_${screaming(r)}`, `${int(resolvedTextPx(m, tier, r))}u`),
    ),
    `_Static_assert(${T}_SAFE_X * 2u + ${T}_SAFE_W == ${T}_LOGICAL_W, "${tier} safe rect must be centered horizontally");`,
    `_Static_assert(${T}_SAFE_Y * 2u + ${T}_SAFE_H == ${T}_LOGICAL_H, "${tier} safe rect must be centered vertically");`,
    "",
    `static const mpx_tier_caps mpx_${tier}_caps = {`,
    `    .logical = { 0, 0, ${T}_LOGICAL_W, ${T}_LOGICAL_H },`,
    `    .safe = { ${T}_SAFE_X, ${T}_SAFE_Y, ${T}_SAFE_W, ${T}_SAFE_H },`,
    `    .poster_w = ${T}_POSTER_W,`,
    `    .poster_h = ${T}_POSTER_H,`,
    `    .poster_gap = ${T}_POSTER_GAP,`,
    `    .max_tex_kb = ${T}_MAX_TEX_KB,`,
    `    .font_weight = ${T}_FONT_WEIGHT,`,
    `    .posters_per_shelf_x2 = ${T}_POSTERS_PER_SHELF_X2,`,
    `    .min_stroke_px = ${T}_MIN_STROKE_PX,`,
    `    .caps = ${T}_CAPS,`,
    "};",
  ].join("\n");
};

export const emitC = (m: Multiplex): string => {
  const dark = m.color.dark;
  const colors = paletteEntries(dark).flatMap(([name, c]) => {
    const N = `MPX_COLOR_${screaming(name)}`;
    const opaque = Color.over(c, dark.canvas);
    return [
      define(`${N}_RGBA8`, `UINT32_C(${hex(Color.toRgba8Packed(c), 8)})`),
      define(`${N}_RGB565`, `UINT16_C(${hex(Color.toRgb565(opaque), 4)})`),
    ];
  });
  const lut = chunk(Easing.lut(m.motion.eased.easing), 10)
    .map((row) => `    ${row.map((v) => `${v}u`).join(", ")},`)
    .join("\n");
  const [x1, y1, x2, y2] = m.motion.eased.easing;
  return `/* ${GENERATED_NOTICE} */
/*
 * Multiplex tokens for the C11 console core (tier2-tier4). Zero allocation: every value is a
 * macro or a static const. Dark palette only (TV tiers are dark-only).
 *
 * Colors: *_RGBA8 is straight-alpha 0xRRGGBBAA. *_RGB565 is the color composited over
 * MPX_COLOR_CANVAS first, for opaque framebuffers without alpha layers (tier4).
 * Fractions are unsigned Q16.16 fixed point (*_Q16): 65536 == 1.0.
 */
#ifndef MPX_TOKENS_H
#define MPX_TOKENS_H

#include <stdint.h>

/* ---- Colors ------------------------------------------------------------ */

${colors.join("\n")}

/* ---- Focus (Lift) -------------------------------------------------------- */

${define("MPX_FOCUS_SCALE_Q16", q16(m.focus.scale))}
${define("MPX_FOCUS_HOVER_SCALE_Q16", q16(m.focus.hoverScale))}
${define("MPX_FOCUS_OUTLINE_WIDTH_PX", `${int(m.focus.outlineWidthPx)}u`)}
${define("MPX_FOCUS_GLOW_RADIUS_PX", `${int(m.focus.glowRadiusPx)}u`)}
${define("MPX_FOCUS_OUTLINE_RGBA8", `UINT32_C(${hex(Color.toRgba8Packed(m.focus.outlineColor), 8)})`)}
${define("MPX_FOCUS_GLOW_RGBA8", `UINT32_C(${hex(Color.toRgba8Packed(m.focus.glowColor), 8)})`)}

/* ---- Motion (baked eased curve: cubic-bezier(${x1}, ${y1}, ${x2}, ${y2})) ---- */

${define("MPX_MOTION_LIFT_MS", `${int(m.motion.eased.liftMs)}u`)}
${define("MPX_MOTION_SHEET_MS", `${int(m.motion.eased.sheetMs)}u`)}
${define("MPX_EASE_LUT_SIZE", `${LUT_SIZE}u`)}
${define("MPX_EASE_ONE", "UINT16_C(65535)")}

/* Eased progress sampled at t = i / 255, fixed point 0..65535. Monotonic non-decreasing. */
static const uint16_t mpx_ease_lut[MPX_EASE_LUT_SIZE] = {
${lut}
};

/* Eased progress for linear progress t (0..65535), interpolating between LUT samples. */
static inline uint16_t mpx_ease_sample(uint16_t t) {
    const uint32_t pos = (uint32_t)t * (MPX_EASE_LUT_SIZE - 1u);
    const uint32_t i = pos / 65535u;
    const uint32_t frac = pos % 65535u;
    if (i >= MPX_EASE_LUT_SIZE - 1u) {
        return mpx_ease_lut[MPX_EASE_LUT_SIZE - 1u];
    }
    const uint32_t a = mpx_ease_lut[i];
    const uint32_t b = mpx_ease_lut[i + 1u];
    return (uint16_t)(a + ((b - a) * frac) / 65535u);
}

/* ---- Primitives ---------------------------------------------------------- */

${primitiveScalars(m)
  .map(([name, v, kind]) =>
    kind === "float"
      ? define(`MPX_${screaming(name)}_Q16`, q16(v))
      : define(`MPX_${screaming(name)}`, `${int(v)}u`),
  )
  .join("\n")}
${primitiveAspects(m)
  .flatMap(([name, a]) => [
    define(`MPX_${screaming(name)}_ASPECT_W`, `${int(a.w)}u`),
    define(`MPX_${screaming(name)}_ASPECT_H`, `${int(a.h)}u`),
  ])
  .join("\n")}

/* ---- Tier capabilities --------------------------------------------------- */

typedef struct mpx_rect {
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t h;
} mpx_rect;

${define("MPX_CAP_BLUR", "(1u << 0)")}
${define("MPX_CAP_ALPHA_LAYERS", "(1u << 1)")}
${define("MPX_CAP_SPRINGS", "(1u << 2)")}
${define("MPX_CAP_SHADOWS", "(1u << 3)")}

typedef struct mpx_tier_caps {
    mpx_rect logical;
    mpx_rect safe;
    uint16_t poster_w;
    uint16_t poster_h;
    uint16_t poster_gap;
    uint16_t max_tex_kb;
    uint16_t font_weight;
    uint8_t posters_per_shelf_x2;
    uint8_t min_stroke_px;
    uint8_t caps;
} mpx_tier_caps;

${C_TIERS.map((t) => tierBlock(m, t)).join("\n\n")}

#endif /* MPX_TOKENS_H */
`;
};
