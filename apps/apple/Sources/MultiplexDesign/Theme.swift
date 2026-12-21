#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Resolved Multiplex tokens for one screen: tier, palette and viewport-relative type and layout.
/// Every size here derives from `MultiplexTokens`; nothing is hand-tuned.
public struct MultiplexTheme: Sendable, Equatable {
    public let tier: MultiplexTier
    public let palette: MultiplexPalette
    public let viewportHeight: Double
    public let topSafeAreaInset: CGFloat

    public init(
        tier: MultiplexTier,
        prefersLight: Bool,
        viewportHeight: Double,
        topSafeAreaInset: CGFloat = 0
    ) {
        self.tier = tier
        palette = MultiplexTokens.palette(for: tier, prefersLight: prefersLight)
        self.viewportHeight = viewportHeight
        self.topSafeAreaInset = max(0, topSafeAreaInset)
    }

    public var capabilities: MultiplexTierCapabilities { MultiplexTokens.capabilities(for: tier) }

    /// Logical-canvas to points: tokens are authored for the tier's logical height.
    public var scale: CGFloat { CGFloat(min(1, viewportHeight / Double(capabilities.logicalHeight))) }

    public func vh(_ percent: Double) -> CGFloat { CGFloat(percent * viewportHeight / 100) }

    /// Hero height: full `heroHeightVh` on wide/TV displays, tightened (~46vh) on compact portrait
    /// iPhones so a complete Continue Watching card sits above the floating Liquid Glass tab bar.
    public func heroHeight(isCompact: Bool) -> CGFloat {
        let pct = isCompact ? MultiplexTokens.Primitive.heroHeightVh * 0.74 : MultiplexTokens.Primitive.heroHeightVh
        return vh(pct)
    }

    public var gap: CGFloat { CGFloat(capabilities.posterGapPx) * scale }
    public var tileRadius: CGFloat { CGFloat(MultiplexTokens.Primitive.tileRadiusPx) }
    public var sheetRadius: CGFloat { CGFloat(MultiplexTokens.Primitive.sheetRadiusPx) }
    public var posterWidth: CGFloat { CGFloat(capabilities.posterWidth) * scale }
    /// Overscan-safe inset for TV tiers (zero on tier 1), never smaller than one gap.
    public var edgeInset: CGFloat {
        max(gap, CGFloat(capabilities.safeX) * CGFloat(viewportHeight) / CGFloat(capabilities.logicalHeight))
    }

    public func size(_ role: MultiplexTypeRole) -> CGFloat {
        CGFloat(MultiplexTokens.Typography.size(role, viewportHeight: viewportHeight, tier: tier))
    }

    public var weight: Font.Weight {
        switch MultiplexTokens.Typography.weight(for: tier) {
        case ..<450: .regular
        case ..<550: .medium
        case ..<650: .semibold
        default: .bold
        }
    }

    /// Token family (falls back to the system face when Geist is not bundled), scaled with
    /// Dynamic Type.
    public func font(_ role: MultiplexTypeRole) -> Font {
        let families = role == .display ? MultiplexTokens.Typography.displayFamilies : MultiplexTokens.Typography.textFamilies
        let textStyle: Font.TextStyle = switch role {
        case .display: .largeTitle
        case .title: .title2
        case .body: .body
        case .caption: .caption
        case .overline: .caption2
        }
        let emphasis: Font.Weight = role == .display || role == .title ? .semibold : weight
        return Font.custom(families.first ?? "", size: size(role), relativeTo: textStyle).weight(emphasis)
    }

    public static let fallback = MultiplexTheme(
        tier: .tier1,
        prefersLight: false,
        viewportHeight: Double(MultiplexTokens.capabilities(for: .tier1).logicalHeight)
    )
}

extension EnvironmentValues {
    @Entry public var multiplexTheme: MultiplexTheme = .fallback
}

private struct ViewportMetrics: Equatable, Sendable {
    let height: Double
    let topSafeAreaInset: CGFloat
}

private struct ThemeRoot: ViewModifier {
    let tier: MultiplexTier
    @Environment(\.colorScheme) private var colorScheme
    @State private var metrics = ViewportMetrics(height: 0, topSafeAreaInset: 0)

    func body(content: Content) -> some View {
        let fallbackHeight = Double(MultiplexTokens.capabilities(for: tier).logicalHeight)
        let resolvedHeight = metrics.height > 0 ? metrics.height : fallbackHeight
        let theme = MultiplexTheme(
            tier: tier,
            prefersLight: colorScheme == .light,
            viewportHeight: resolvedHeight,
            topSafeAreaInset: metrics.topSafeAreaInset
        )
        content
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .environment(\.multiplexTheme, theme)
            .tint(theme.palette.accent.color)
            .foregroundStyle(theme.palette.textPrimary.color)
            .background(theme.palette.canvas.color.ignoresSafeArea())
            .onGeometryChange(for: ViewportMetrics.self) { proxy in
                ViewportMetrics(
                    height: Double(proxy.size.height),
                    topSafeAreaInset: proxy.safeAreaInsets.top
                )
            } action: { newMetrics in
                if newMetrics.height > 0 {
                    metrics = newMetrics
                }
            }
            .preferredColorScheme(MultiplexTokens.capabilities(for: tier).lightMode ? nil : .dark)
    }
}

extension View {
    /// Resolves the Multiplex theme for `tier` from the live viewport and color scheme.
    public func multiplexThemeRoot(tier: MultiplexTier) -> some View {
        modifier(ThemeRoot(tier: tier))
    }
}
#endif
