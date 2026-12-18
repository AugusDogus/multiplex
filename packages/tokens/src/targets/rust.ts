import { Color } from "../color.ts";
import { Easing } from "../easing.ts";
import {
  type Multiplex,
  type Palette,
  TIERS,
  TYPE_ROLES,
  type Tier,
  resolvedTextPx,
  safeRect,
} from "../schema.ts";
import {
  CAP_FIELDS,
  GENERATED_NOTICE,
  quotedList,
  float,
  hex,
  int,
  paletteEntries,
  pascal,
  primitiveAspects,
  primitiveScalars,
  screaming,
  snake,
} from "./shared.ts";

const RUST_TYPE = { bool: "bool", int: "u32", float: "f32" } as const;

const rgba = (c: Color): string => {
  const { r, g, b, a } = Color.toRgba8(c);
  return `Rgba8::new(${hex(r, 2)}, ${hex(g, 2)}, ${hex(b, 2)}, ${hex(a, 2)})`;
};

const palette = (p: Palette): string =>
  `Palette {\n${paletteEntries(p)
    .map(([name, c]) => `    ${snake(name)}: ${rgba(c)},`)
    .join("\n")}\n}`;

const caps = (m: Multiplex, tier: Tier): string => {
  const c = m.tier[tier];
  const safe = safeRect(c);
  const fields = CAP_FIELDS.map(({ key, kind }) => {
    const v = c[key];
    const literal = typeof v === "boolean" ? String(v) : kind === "float" ? float(v) : int(v);
    return `    ${snake(key)}: ${literal},`;
  });
  return `pub const ${screaming(tier)}: TierCapabilities = TierCapabilities {\n${fields.join("\n")}\n    safe_rect: Rect { x: ${int(safe.x)}, y: ${int(safe.y)}, w: ${int(safe.w)}, h: ${int(safe.h)} },\n};`;
};

const chunk = <T>(xs: ReadonlyArray<T>, size: number): ReadonlyArray<ReadonlyArray<T>> =>
  Array.from({ length: Math.ceil(xs.length / size) }, (_, i) =>
    xs.slice(i * size, i * size + size),
  );

const stringLiteralList = (xs: ReadonlyArray<string>): string => `[${quotedList(xs)}]`;

export const emitRust = (m: Multiplex): string => {
  const [x1, y1, x2, y2] = m.motion.eased.easing;
  const lut = chunk(Easing.lut(m.motion.eased.easing), 12)
    .map((row) => `    ${row.join(", ")},`)
    .join("\n");
  return `// ${GENERATED_NOTICE}
// Multiplex design tokens for Rune (desktop, Xbox One/X) and the shared Rust client core.
// Usable as a module file (\`mod multiplex_tokens;\`) or via \`include!\`.

/// sRGB color, straight alpha, 8 bits per channel.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct Rgba8 {
    pub r: u8,
    pub g: u8,
    pub b: u8,
    pub a: u8,
}

impl Rgba8 {
    pub const fn new(r: u8, g: u8, b: u8, a: u8) -> Self {
        Self { r, g, b, a }
    }

    /// Packed \`0xRRGGBBAA\`.
    pub const fn packed(self) -> u32 {
        ((self.r as u32) << 24) | ((self.g as u32) << 16) | ((self.b as u32) << 8) | (self.a as u32)
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct Rect {
    pub x: u32,
    pub y: u32,
    pub w: u32,
    pub h: u32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct Aspect {
    pub w: u32,
    pub h: u32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Tier {
${TIERS.map((t) => `    ${pascal(t)},`).join("\n")}
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum TypeRole {
${TYPE_ROLES.map((r) => `    ${pascal(r)},`).join("\n")}
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct TierCapabilities {
${CAP_FIELDS.map(({ key, kind }) => `    pub ${snake(key)}: ${RUST_TYPE[kind]},`).join("\n")}
    /// Overscan-safe rect in logical pixels.
    pub safe_rect: Rect,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct Palette {
${paletteEntries(m.color.dark)
  .map(([name]) => `    pub ${snake(name)}: Rgba8,`)
  .join("\n")}
}

pub const DARK: Palette = ${palette(m.color.dark)};

/// Tier 1 only. TV tiers are dark-only; use [\`palette\`].
pub const LIGHT: Palette = ${palette(m.color.light)};

${TIERS.map((t) => caps(m, t)).join("\n\n")}

pub const fn capabilities(tier: Tier) -> TierCapabilities {
    match tier {
${TIERS.map((t) => `        Tier::${pascal(t)} => ${screaming(t)},`).join("\n")}
    }
}

pub const fn palette(tier: Tier, prefers_light: bool) -> Palette {
    if prefers_light && capabilities(tier).light_mode {
        LIGHT
    } else {
        DARK
    }
}

pub mod typography {
    use super::{Tier, TypeRole};

    pub const DISPLAY_FAMILIES: &[&str] = &${stringLiteralList(m.typography.fontFamily.display)};
    pub const TEXT_FAMILIES: &[&str] = &${stringLiteralList(m.typography.fontFamily.text)};

    /// Percent of viewport height.
    pub const fn size_vh(role: TypeRole) -> f32 {
        match role {
${TYPE_ROLES.map((r) => `            TypeRole::${pascal(r)} => ${float(m.typography.sizeVh[r])},`).join("\n")}
        }
    }

    pub const fn min_text_px(tier: Tier) -> u32 {
        match tier {
${TIERS.map((t) => `            Tier::${pascal(t)} => ${int(m.typography.minTextPx[t])},`).join("\n")}
        }
    }

    pub const fn weight(tier: Tier) -> u16 {
        match tier {
${TIERS.map((t) => `            Tier::${pascal(t)} => ${int(m.typography.weight[t])},`).join("\n")}
        }
    }

    /// Precomputed px at each tier's logical height: max(round(vh * h / 100), min_text_px).
    pub const fn resolved_px(tier: Tier, role: TypeRole) -> u32 {
        match (tier, role) {
${TIERS.flatMap((t) => TYPE_ROLES.map((r) => `            (Tier::${pascal(t)}, TypeRole::${pascal(r)}) => ${int(resolvedTextPx(m, t, r))},`)).join("\n")}
        }
    }
}

/// Lift focus treatment.
pub mod focus {
    use super::Rgba8;

    pub const SCALE: f32 = ${float(m.focus.scale)};
    pub const HOVER_SCALE: f32 = ${float(m.focus.hoverScale)};
    pub const OUTLINE_WIDTH_PX: u32 = ${int(m.focus.outlineWidthPx)};
    pub const GLOW_RADIUS_PX: u32 = ${int(m.focus.glowRadiusPx)};
    pub const OUTLINE_COLOR: Rgba8 = ${rgba(m.focus.outlineColor)};
    pub const GLOW_COLOR: Rgba8 = ${rgba(m.focus.glowColor)};
}

pub mod motion {
    /// Tier 1-2 only (\`TierCapabilities::springs\`).
    pub const SPRING_RESPONSE: f32 = ${float(m.motion.spring.response)};
    pub const SPRING_DAMPING: f32 = ${float(m.motion.spring.damping)};
    pub const LIFT_MS: u32 = ${int(m.motion.eased.liftMs)};
    pub const SHEET_MS: u32 = ${int(m.motion.eased.sheetMs)};
    pub const EASING: [f32; 4] = [${float(x1)}, ${float(y1)}, ${float(x2)}, ${float(y2)}];

    /// Eased progress sampled at t = i / 255, fixed point 0..=65535.
    pub const EASE_LUT: [u16; 256] = [
${lut}
    ];
}

pub mod primitive {
    use super::Aspect;

${primitiveScalars(m)
  .map(
    ([name, v, kind]) =>
      `    pub const ${screaming(name)}: ${RUST_TYPE[kind]} = ${kind === "float" ? float(v) : int(v)};`,
  )
  .join("\n")}
${primitiveAspects(m)
  .map(
    ([name, a]) =>
      `    pub const ${screaming(name)}: Aspect = Aspect { w: ${int(a.w)}, h: ${int(a.h)} };`,
  )
  .join("\n")}
}
`;
};
