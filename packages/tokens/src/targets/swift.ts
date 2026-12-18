import { Color } from "../color.ts";
import { type Multiplex, type Palette, TIERS, TYPE_ROLES, type Tier } from "../schema.ts";
import {
  CAP_FIELDS,
  GENERATED_NOTICE,
  quotedList,
  float,
  hex,
  int,
  paletteEntries,
  primitiveAspects,
  primitiveScalars,
} from "./shared.ts";

const SWIFT_TYPE = { bool: "Bool", int: "Int", float: "Double" } as const;

const rgba = (c: Color): string => `MultiplexRGBA(rgba8: ${hex(Color.toRgba8Packed(c), 8)})`;

const palette = (p: Palette): string =>
  `MultiplexPalette(\n${paletteEntries(p)
    .map(([name, c]) => `        ${name}: ${rgba(c)}`)
    .join(",\n")}\n    )`;

const caps = (m: Multiplex, tier: Tier): string => {
  const c = m.tier[tier];
  const args = CAP_FIELDS.map(({ key, kind }) => {
    const v = c[key];
    const literal = typeof v === "boolean" ? String(v) : kind === "float" ? float(v) : int(v);
    return `                ${key}: ${literal}`;
  });
  return `        case .${tier}:\n            return MultiplexTierCapabilities(\n${args.join(",\n")}\n            )`;
};

const perTierSwitch = (name: string, values: Readonly<Record<Tier, number>>): string =>
  [
    `        public static func ${name}(for tier: MultiplexTier) -> Int {`,
    "            switch tier {",
    ...TIERS.map((t) => `            case .${t}: return ${int(values[t])}`),
    "            }",
    "        }",
  ].join("\n");

const stringLiteralList = (xs: ReadonlyArray<string>): string => `[${quotedList(xs)}]`;

export const emitSwift = (m: Multiplex): string => {
  const [x1, y1, x2, y2] = m.motion.eased.easing;
  return `// ${GENERATED_NOTICE}
// Swift 6, strict concurrency safe: every token is an immutable Sendable value.

#if canImport(SwiftUI)
import SwiftUI
#endif

/// sRGB color with straight alpha, stored as packed 0xRRGGBBAA.
public struct MultiplexRGBA: Sendable, Hashable {
    public let rgba8: UInt32

    public init(rgba8: UInt32) {
        self.rgba8 = rgba8
    }

    public var red: Double { Double((rgba8 >> 24) & 0xFF) / 255.0 }
    public var green: Double { Double((rgba8 >> 16) & 0xFF) / 255.0 }
    public var blue: Double { Double((rgba8 >> 8) & 0xFF) / 255.0 }
    public var alpha: Double { Double(rgba8 & 0xFF) / 255.0 }
}

public struct MultiplexAspect: Sendable, Hashable {
    public let width: Int
    public let height: Int

    public var ratio: Double { Double(width) / Double(height) }
}

public enum MultiplexTier: String, Sendable, Hashable, CaseIterable {
${TIERS.map((t) => `    case ${t}`).join("\n")}
}

public enum MultiplexTypeRole: String, Sendable, Hashable, CaseIterable {
${TYPE_ROLES.map((r) => `    case ${r}`).join("\n")}
}

public struct MultiplexTierCapabilities: Sendable, Hashable {
${CAP_FIELDS.map(({ key, kind }) => `    public let ${key}: ${SWIFT_TYPE[kind]}`).join("\n")}

    /// Overscan-safe rect in logical pixels; insets are split evenly across opposite edges.
    public var safeX: Int { Int((Double(logicalWidth) * safeAreaPct / 200.0).rounded()) }
    public var safeY: Int { Int((Double(logicalHeight) * safeAreaPct / 200.0).rounded()) }
    public var safeWidth: Int { logicalWidth - 2 * safeX }
    public var safeHeight: Int { logicalHeight - 2 * safeY }
}

public struct MultiplexPalette: Sendable, Hashable {
${paletteEntries(m.color.dark)
  .map(([name]) => `    public let ${name}: MultiplexRGBA`)
  .join("\n")}
}

public enum MultiplexTokens {
    public static let dark = ${palette(m.color.dark)}

    /// Tier 1 only. TV tiers are dark-only; use \`palette(for:prefersLight:)\`.
    public static let light = ${palette(m.color.light)}

    public static func palette(for tier: MultiplexTier, prefersLight: Bool) -> MultiplexPalette {
        prefersLight && capabilities(for: tier).lightMode ? light : dark
    }

    public static func capabilities(for tier: MultiplexTier) -> MultiplexTierCapabilities {
        switch tier {
${TIERS.map((t) => caps(m, t)).join("\n")}
        }
    }

    public enum Typography {
        public static let displayFamilies: [String] = ${stringLiteralList(m.typography.fontFamily.display)}
        public static let textFamilies: [String] = ${stringLiteralList(m.typography.fontFamily.text)}

        /// Percent of viewport height.
        public static func sizeVh(_ role: MultiplexTypeRole) -> Double {
            switch role {
${TYPE_ROLES.map((r) => `            case .${r}: return ${float(m.typography.sizeVh[r])}`).join("\n")}
            }
        }

${perTierSwitch("minTextPx", m.typography.minTextPx)}

${perTierSwitch("weight", m.typography.weight)}

        /// Resolved size in points: max(vh * viewportHeight / 100, minTextPx(tier)).
        public static func size(_ role: MultiplexTypeRole, viewportHeight: Double, tier: MultiplexTier) -> Double {
            max(sizeVh(role) * viewportHeight / 100.0, Double(minTextPx(for: tier)))
        }
    }

    /// Lift focus treatment.
    public enum Focus {
        public static let scale: Double = ${float(m.focus.scale)}
        public static let hoverScale: Double = ${float(m.focus.hoverScale)}
        public static let outlineWidthPx: Int = ${int(m.focus.outlineWidthPx)}
        public static let glowRadiusPx: Int = ${int(m.focus.glowRadiusPx)}
        public static let outlineColor = ${rgba(m.focus.outlineColor)}
        public static let glowColor = ${rgba(m.focus.glowColor)}
    }

    public enum Motion {
        /// Tier 1-2 only (\`MultiplexTierCapabilities.springs\`).
        public static let springResponse: Double = ${float(m.motion.spring.response)}
        public static let springDampingFraction: Double = ${float(m.motion.spring.damping)}
        public static let liftMs: Int = ${int(m.motion.eased.liftMs)}
        public static let sheetMs: Int = ${int(m.motion.eased.sheetMs)}
        public static let easing: (x1: Double, y1: Double, x2: Double, y2: Double) = (${float(x1)}, ${float(y1)}, ${float(x2)}, ${float(y2)})
    }

    public enum Primitive {
${primitiveScalars(m)
  .map(
    ([name, v, kind]) =>
      `        public static let ${name}: ${SWIFT_TYPE[kind]} = ${kind === "float" ? float(v) : int(v)}`,
  )
  .join("\n")}
${primitiveAspects(m)
  .map(
    ([name, a]) =>
      `        public static let ${name} = MultiplexAspect(width: ${int(a.w)}, height: ${int(a.h)})`,
  )
  .join("\n")}
    }
}

/// Gate for Liquid Glass and material blur: only tiers that blur alpha layers may use it.
public enum Glass {
    public static func isAvailable(on tier: MultiplexTier) -> Bool {
        let caps = MultiplexTokens.capabilities(for: tier)
        return caps.blur && caps.alphaLayers
    }
}

#if canImport(SwiftUI)
extension MultiplexRGBA {
    public var color: Color { Color(.sRGB, red: red, green: green, blue: blue, opacity: alpha) }
}

extension MultiplexTokens.Motion {
    /// Lift animation for a tier: spring on tier1-tier2, baked eased curve otherwise.
    public static func lift(for tier: MultiplexTier) -> Animation {
        if MultiplexTokens.capabilities(for: tier).springs {
            return .spring(response: springResponse, dampingFraction: springDampingFraction)
        }
        return .timingCurve(easing.x1, easing.y1, easing.x2, easing.y2, duration: Double(liftMs) / 1000.0)
    }
}
#endif
`;
};
