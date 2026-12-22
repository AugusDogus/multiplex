import { Color } from "../color.ts";
import { Easing } from "../easing.ts";
import { type Multiplex, type Palette, TIERS, TYPE_ROLES, type Tier } from "../schema.ts";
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
} from "./shared.ts";

const KOTLIN_TYPE = { bool: "Boolean", int: "Int", float: "Float" } as const;

const kfloat = (n: number): string => `${float(n)}f`;

/** Compose `Color(0xAARRGGBB)`. */
const color = (c: Color): string => {
  const { r, g, b, a } = Color.toRgba8(c);
  return `Color(${hex(((a << 24) | (r << 16) | (g << 8) | b) >>> 0, 8)})`;
};

const palette = (p: Palette): string =>
  `MultiplexPalette(\n${paletteEntries(p)
    .map(([name, c]) => `        ${name} = ${color(c)},`)
    .join("\n")}\n    )`;

const caps = (m: Multiplex, tier: Tier): string => {
  const c = m.tier[tier];
  const args = CAP_FIELDS.map(({ key, kind }) => {
    const v = c[key];
    const literal = typeof v === "boolean" ? String(v) : kind === "float" ? kfloat(v) : int(v);
    return `            ${key} = ${literal},`;
  });
  return `        MultiplexTier.${pascal(tier)} -> MultiplexTierCapabilities(\n${args.join("\n")}\n        )`;
};

const perTier = (name: string, values: Readonly<Record<Tier, number>>): string =>
  [
    `        fun ${name}(tier: MultiplexTier): Int = when (tier) {`,
    ...TIERS.map((t) => `            MultiplexTier.${pascal(t)} -> ${int(values[t])}`),
    "        }",
  ].join("\n");

const COLOR_SCHEME_ARGS = [
  ["primary", "accent"],
  ["onPrimary", "onAccent"],
  ["primaryContainer", "surface3"],
  ["onPrimaryContainer", "textPrimary"],
  ["secondary", "textSecondary"],
  ["onSecondary", "canvas"],
  ["secondaryContainer", "surface3"],
  ["onSecondaryContainer", "textPrimary"],
  ["tertiary", "textSecondary"],
  ["onTertiary", "canvas"],
  ["tertiaryContainer", "surface2"],
  ["onTertiaryContainer", "textPrimary"],
  ["background", "canvas"],
  ["onBackground", "textPrimary"],
  ["surface", "surface1"],
  ["onSurface", "textPrimary"],
  ["surfaceVariant", "surface2"],
  ["onSurfaceVariant", "textSecondary"],
  ["surfaceContainerLowest", "canvas"],
  ["surfaceContainerLow", "surface1"],
  ["surfaceContainer", "surface2"],
  ["surfaceContainerHigh", "surface3"],
  ["surfaceContainerHighest", "surface4"],
  ["inverseSurface", "textPrimary"],
  ["inverseOnSurface", "canvas"],
  ["inversePrimary", "onAccent"],
  ["outline", "textTertiary"],
  ["outlineVariant", "surface4"],
  ["error", "live"],
  ["onError", "onState"],
]
  .map(([param, field]) => `\n            ${param} = ${field},`)
  .join("")
  .concat("\n        ");

const stringLiteralList = (xs: ReadonlyArray<string>): string => `listOf(${quotedList(xs)})`;

export const emitKotlin = (m: Multiplex): string => {
  const [x1, y1, x2, y2] = m.motion.eased.easing;
  return `// ${GENERATED_NOTICE}
@file:Suppress("MagicNumber")

package gg.multiplex.tokens

import androidx.compose.animation.core.AnimationSpec
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import kotlin.math.max
import kotlin.math.roundToInt

enum class MultiplexTier { ${TIERS.map(pascal).join(", ")} }

enum class MultiplexTypeRole { ${TYPE_ROLES.map(pascal).join(", ")} }

data class MultiplexAspect(val width: Int, val height: Int) {
    val ratio: Float get() = width.toFloat() / height.toFloat()
}

data class MultiplexTierCapabilities(
${CAP_FIELDS.map(({ key, kind }) => `    val ${key}: ${KOTLIN_TYPE[kind]},`).join("\n")}
) {
    /** Overscan-safe rect in logical pixels; insets are split evenly across opposite edges. */
    val safeX: Int get() = (logicalWidth * safeAreaPct / 200f).roundToInt()
    val safeY: Int get() = (logicalHeight * safeAreaPct / 200f).roundToInt()
    val safeWidth: Int get() = logicalWidth - 2 * safeX
    val safeHeight: Int get() = logicalHeight - 2 * safeY
}

data class MultiplexPalette(
${paletteEntries(m.color.dark)
  .map(([name]) => `    val ${name}: Color,`)
  .join("\n")}
)

object MultiplexTokens {
    val Dark = ${palette(m.color.dark)}

    /** Tier 1 only. TV tiers are dark-only; use [palette]. */
    val Light = ${palette(m.color.light)}

    fun palette(tier: MultiplexTier, prefersLight: Boolean): MultiplexPalette =
        if (prefersLight && capabilities(tier).lightMode) Light else Dark

    fun capabilities(tier: MultiplexTier): MultiplexTierCapabilities = when (tier) {
${TIERS.map((t) => caps(m, t)).join("\n")}
    }

    object Typography {
        val DisplayFamilies: List<String> = ${stringLiteralList(m.typography.fontFamily.display)}
        val TextFamilies: List<String> = ${stringLiteralList(m.typography.fontFamily.text)}

        /** Percent of viewport height. */
        fun sizeVh(role: MultiplexTypeRole): Float = when (role) {
${TYPE_ROLES.map((r) => `            MultiplexTypeRole.${pascal(r)} -> ${kfloat(m.typography.sizeVh[r])}`).join("\n")}
        }

${perTier("minTextPx", m.typography.minTextPx)}

${perTier("weight", m.typography.weight)}

        /** Resolved size: max(vh * viewportHeight / 100, minTextPx(tier)). */
        fun size(role: MultiplexTypeRole, viewportHeight: Dp, tier: MultiplexTier): Dp =
            max(sizeVh(role) * viewportHeight.value / 100f, minTextPx(tier).toFloat()).dp
    }

    /** Lift focus treatment. */
    object Focus {
        const val Scale: Float = ${kfloat(m.focus.scale)}
        const val HoverScale: Float = ${kfloat(m.focus.hoverScale)}
        val OutlineWidth: Dp = ${int(m.focus.outlineWidthPx)}.dp
        val GlowRadius: Dp = ${int(m.focus.glowRadiusPx)}.dp
        val OutlineColor = ${color(m.focus.outlineColor)}
        val GlowColor = ${color(m.focus.glowColor)}
    }

    object Motion {
        /** Tier 1-2 only ([MultiplexTierCapabilities.springs]). */
        const val SpringResponse: Float = ${kfloat(m.motion.spring.response)}
        const val SpringDampingRatio: Float = ${kfloat(m.motion.spring.damping)}
        /** Unit-mass stiffness derived from response: (2π / response)². */
        const val SpringStiffness: Float = ${kfloat(Math.round(Easing.springStiffness(m.motion.spring.response) * 1000) / 1000)}
        const val LiftMs: Int = ${int(m.motion.eased.liftMs)}
        const val SheetMs: Int = ${int(m.motion.eased.sheetMs)}
        val Easing = CubicBezierEasing(${kfloat(x1)}, ${kfloat(y1)}, ${kfloat(x2)}, ${kfloat(y2)})

        /** Lift animation for a tier: spring on tier1-tier2, baked eased curve otherwise. */
        fun <T> lift(tier: MultiplexTier): AnimationSpec<T> =
            if (capabilities(tier).springs) {
                spring(dampingRatio = SpringDampingRatio, stiffness = SpringStiffness)
            } else {
                tween(durationMillis = LiftMs, easing = Easing)
            }
    }

    object Primitive {
${primitiveScalars(m)
  .map(
    ([name, v, kind]) =>
      `        const val ${pascal(name)}: ${KOTLIN_TYPE[kind]} = ${kind === "float" ? kfloat(v) : int(v)}`,
  )
  .join("\n")}
${primitiveAspects(m)
  .map(([name, a]) => `        val ${pascal(name)} = MultiplexAspect(${int(a.w)}, ${int(a.h)})`)
  .join("\n")}
    }
}

/** Material 3 Expressive color scheme mapped from a Multiplex palette. */
fun MultiplexPalette.toColorScheme(dark: Boolean): ColorScheme =
    if (dark) {
        darkColorScheme(${COLOR_SCHEME_ARGS})
    } else {
        lightColorScheme(${COLOR_SCHEME_ARGS})
    }
`;
};
