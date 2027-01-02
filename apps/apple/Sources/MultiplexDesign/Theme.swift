#if os(iOS) || os(tvOS)
import CoreText
import MultiplexDesignTokens
import SwiftUI

/// Resolved Multiplex tokens for one screen: tier, palette and viewport-relative type and layout.
/// Every size here derives from `MultiplexTokens`; nothing is hand-tuned.
public struct MultiplexTheme: Sendable, Equatable {
    public let tier: MultiplexTier
    public let palette: MultiplexPalette
    public let viewportHeight: Double
    /// Live viewport width in points; `0` until the first layout pass reports it.
    public let viewportWidth: Double
    public let topSafeAreaInset: CGFloat
    public let dynamicTypeSize: DynamicTypeSize

    public init(
        tier: MultiplexTier,
        prefersLight: Bool,
        viewportHeight: Double,
        viewportWidth: Double = 0,
        topSafeAreaInset: CGFloat = 0,
        dynamicTypeSize: DynamicTypeSize = .large
    ) {
        self.tier = tier
        palette = MultiplexTokens.palette(for: tier, prefersLight: prefersLight)
        self.viewportHeight = viewportHeight
        self.viewportWidth = max(0, viewportWidth)
        self.topSafeAreaInset = max(0, topSafeAreaInset)
        self.dynamicTypeSize = dynamicTypeSize
    }

    public var capabilities: MultiplexTierCapabilities { MultiplexTokens.capabilities(for: tier) }

    /// Logical-canvas to points: tokens are authored for the tier's logical height.
    public var scale: CGFloat { CGFloat(min(1, viewportHeight / Double(capabilities.logicalHeight))) }

    public func vh(_ percent: Double) -> CGFloat { CGFloat(percent * viewportHeight / 100) }

    public var gap: CGFloat { CGFloat(capabilities.posterGapPx) * scale }

    /// Tighter inter-tile gap for compact iPhone shelves and grids (half the tier poster gap).
    public var compactGap: CGFloat { gap / 2 }

    /// Full posters per compact iPhone shelf row; the next poster peeks by half of
    /// `shelfPeekFraction` so the row reads as scrollable without crowding.
    public static let compactPostersPerRow = 2

    /// True when the viewport is a portrait phone canvas where poster rows size to width.
    private var isPortraitViewport: Bool {
        viewportWidth > 0 && viewportWidth < viewportHeight
    }

    /// Compact iPhone shelf poster width: two full posters plus a quiet peek of the third.
    /// Falls back to `posterWidth` until width is known or in landscape.
    public var compactPosterWidth: CGFloat {
        guard isPortraitViewport else { return posterWidth }
        let columns = CGFloat(Self.compactPostersPerRow)
        let peek = CGFloat(MultiplexTokens.Primitive.shelfPeekFraction) / 2
        let available = CGFloat(viewportWidth) - edgeInset - compactGap * columns
        return max(0, available / (columns + peek))
    }

    /// Compact iPhone grid column width for `columns` fixed columns between `edgeInset`s with
    /// `compactGap` gutters. Falls back to `posterWidth` until width is known or in landscape.
    public func compactGridWidth(columns: Int) -> CGFloat {
        guard isPortraitViewport, columns > 0 else { return posterWidth }
        let count = CGFloat(columns)
        let gutters = compactGap * (count - 1)
        return max(0, (CGFloat(viewportWidth) - edgeInset * 2 - gutters) / count)
    }

    /// One-hairline stroke (half the tier minimum stroke) for quiet artwork borders.
    public var hairline: CGFloat { CGFloat(capabilities.minStrokePx) / 2 }

    /// Quiet hairline tint shared by tile borders and quiet buttons.
    public var hairlineColor: Color {
        palette.textPrimary.color.opacity(MultiplexTokens.Focus.glowColor.alpha / 4)
    }

    /// Shared height of the quiet controls in screen headers: library tabs, filters and sorts.
    public var headerControlHeight: CGFloat { size(.body) + gap * 0.7 }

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

    /// Token family scaled with Dynamic Type: display headlines are bold, titles semibold, and
    /// text roles use the tier weight. Falls back to the system face when no token family is
    /// registered, because `Font.custom` with a missing family silently drops `.weight`.
    public func font(_ role: MultiplexTypeRole) -> Font {
        let families = role == .display ? MultiplexTokens.Typography.displayFamilies : MultiplexTokens.Typography.textFamilies
        let textStyle: Font.TextStyle = switch role {
        case .display: .largeTitle
        case .title: .title2
        case .body: .body
        case .caption: .caption
        case .overline: .caption2
        }
        let emphasis: Font.Weight = switch role {
        case .display: .bold
        case .title: .semibold
        case .body, .caption, .overline: weight
        }
        let headline = role == .display || role == .title
        return resolvedFont(families: families, size: size(role), textStyle: textStyle, headline: headline)
            .weight(emphasis)
    }

    /// The quietest text, for dense secondary metadata: just under `overline`, and never below the
    /// tier's smallest legible size (`minTextPx`), which is what a phone gets.
    public var fineFont: Font {
        let size = max(CGFloat(MultiplexTokens.Typography.minTextPx(for: tier)), size(.overline) * 0.85)
        return resolvedFont(families: MultiplexTokens.Typography.textFamilies, size: size, textStyle: .caption2, headline: false)
            .weight(weight)
    }

    private func resolvedFont(families: [String], size: CGFloat, textStyle: Font.TextStyle, headline: Bool) -> Font {
        if let family = families.first(where: Self.registeredFamilies.contains) {
            return Font.custom(family, size: size, relativeTo: textStyle)
        }
        return Font.system(size: size * Self.dynamicTypeScale(dynamicTypeSize, headline: headline))
    }

    /// Font families registered with the process (system plus any bundled token faces).
    private static let registeredFamilies: Set<String> = {
        let names = CTFontManagerCopyAvailableFontFamilyNames() as? [String] ?? []
        return Set(names)
    }()

    /// Apple's Dynamic Type point-size ladders (`largeTitle` and `body`), one entry per
    /// `DynamicTypeSize.allCases` from `.xSmall` to `.accessibility5`. `Font.system(size:)` does
    /// not scale by itself, so the system-face fallback multiplies by the ratio to `.large`.
    private static let headlineLadder: [Double] = [31, 32, 33, 34, 36, 38, 40, 44, 48, 52, 56, 60]
    private static let textLadder: [Double] = [14, 15, 16, 17, 19, 21, 23, 28, 33, 40, 47, 53]

    private static func dynamicTypeScale(_ size: DynamicTypeSize, headline: Bool) -> CGFloat {
        let ladder = headline ? headlineLadder : textLadder
        guard
            let index = DynamicTypeSize.allCases.firstIndex(of: size),
            let base = DynamicTypeSize.allCases.firstIndex(of: .large),
            ladder.indices.contains(index), ladder.indices.contains(base)
        else { return 1 }
        return CGFloat(ladder[index] / ladder[base])
    }

    /// This theme for the video player: always dark, and sized by the longer side, so text and
    /// controls keep their upright size when a phone turns to landscape.
    public var forPlayer: MultiplexTheme {
        MultiplexTheme(
            tier: tier,
            prefersLight: false,
            viewportHeight: max(viewportHeight, viewportWidth),
            viewportWidth: min(viewportHeight, viewportWidth),
            topSafeAreaInset: topSafeAreaInset,
            dynamicTypeSize: dynamicTypeSize
        )
    }

    /// This theme for a page of its own `width`: an iPad's sidebar takes some of the window.
    public func onPage(width: CGFloat) -> MultiplexTheme {
        MultiplexTheme(
            tier: tier,
            prefersLight: palette == MultiplexTokens.palette(for: tier, prefersLight: true),
            viewportHeight: viewportHeight,
            viewportWidth: Double(width),
            topSafeAreaInset: topSafeAreaInset,
            dynamicTypeSize: dynamicTypeSize
        )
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
    let width: Double
    let topSafeAreaInset: CGFloat
}

private struct ThemeRoot: ViewModifier {
    let tier: MultiplexTier
    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.dynamicTypeSize) private var dynamicTypeSize
    @State private var metrics = ViewportMetrics(height: 0, width: 0, topSafeAreaInset: 0)

    func body(content: Content) -> some View {
        let fallbackHeight = Double(MultiplexTokens.capabilities(for: tier).logicalHeight)
        let resolvedHeight = metrics.height > 0 ? metrics.height : fallbackHeight
        let theme = MultiplexTheme(
            tier: tier,
            prefersLight: colorScheme == .light,
            viewportHeight: resolvedHeight,
            viewportWidth: metrics.width,
            topSafeAreaInset: metrics.topSafeAreaInset,
            dynamicTypeSize: dynamicTypeSize
        )
        content
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .environment(\.multiplexTheme, theme)
            #if os(iOS)
            // Neither of these on Apple TV: the sidebar's icons and the buttons of the system's questions would keep the
            // color when they have focus, white on white.
            .tint(theme.palette.accent.color)
            .foregroundStyle(theme.palette.textPrimary.color)
            #endif
            .background(theme.palette.canvas.color.ignoresSafeArea())
            .background {
                // Measured past the keyboard: type must not shrink while someone is typing.
                Color.clear
                    .onGeometryChange(for: ViewportMetrics.self) { proxy in
                        ViewportMetrics(
                            height: Double(proxy.size.height),
                            width: Double(proxy.size.width),
                            topSafeAreaInset: proxy.safeAreaInsets.top
                        )
                    } action: { newMetrics in
                        if newMetrics.height > 0 {
                            metrics = newMetrics
                        }
                    }
                    #if os(tvOS)
                    // TV sizes are authored for the whole 1080-line screen, not the title-safe part.
                    .ignoresSafeArea()
                    #else
                    .ignoresSafeArea(.keyboard)
                    #endif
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
