#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Full-bleed featured item: backdrop, smooth top-down and bottom-up canvas scrims, title,
/// summary and content-layer actions. When `bleedTop` is true, artwork and the top-down scrim extend
/// seamlessly behind the status bar and floating header with zero hard horizontal seam.
/// Compact iPhones use a restrained title and can drop the synopsis so shelves can breathe.
public struct MultiplexHero<Actions: View>: View {
    let title: String
    let metadata: String?
    let summary: String?
    let backdrop: URL?
    let bleedTop: Bool
    let summaryWhenCompact: Bool
    let titleLineLimit: Int
    let actions: Actions
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    /// - Parameter summaryWhenCompact: `false` keeps compact iPhone heroes calm (Home) by leaving
    ///   the synopsis to Details; wide screens always show it.
    /// - Parameter titleLineLimit: Detail pages raise it to show long titles whole; the hero grows
    ///   past its usual height to fit them.
    public init(
        title: String,
        metadata: String? = nil,
        summary: String? = nil,
        backdrop: URL?,
        bleedTop: Bool = false,
        summaryWhenCompact: Bool = true,
        titleLineLimit: Int = 2,
        @ViewBuilder actions: () -> Actions
    ) {
        self.title = title
        self.metadata = metadata
        self.summary = summary
        self.backdrop = backdrop
        self.bleedTop = bleedTop
        self.summaryWhenCompact = summaryWhenCompact
        self.titleLineLimit = titleLineLimit
        self.actions = actions()
    }

    public var body: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        let baseHeight = theme.heroHeight(isCompact: isCompact)
        let topInset: CGFloat = bleedTop ? theme.topSafeAreaInset : 0
        let totalHeight = baseHeight + topInset
        let contentMaxWidth: CGFloat? = isCompact
            ? nil
            : baseHeight * CGFloat(MultiplexTokens.Primitive.heroBackdrop.ratio)
                * CGFloat(MultiplexTokens.Primitive.heroLogoMaxWidthPct / 100)

        // Text sets the height, so a long title grows the hero; the artwork fills whatever results.
        VStack(alignment: .leading, spacing: isCompact ? theme.gap / 3 : theme.gap / 2) {
            Text(title)
                .font(isCompact ? theme.font(.title).weight(.bold) : theme.font(.display))
                .lineLimit(titleLineLimit)
                .accessibilityAddTraits(.isHeader)
            // Metadata sits under the headline in a quiet secondary line, matching Web and Desktop.
            if let metadata, !metadata.isEmpty {
                Text(metadata)
                    .font(theme.font(.caption).weight(.medium))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .lineLimit(1)
            }
            // Compact Home heroes stay calm: the synopsis lives in Details, not over artwork.
            if !isCompact || summaryWhenCompact, let summary, !summary.isEmpty {
                Text(summary)
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .lineLimit(isCompact ? 2 : 3)
            }
            // One line per button on the narrowest iPhones: labels tighten before they truncate.
            HStack(spacing: theme.gap / 2) { actions }
                .font(isCompact ? theme.font(.caption).weight(.semibold) : nil)
                .lineLimit(1)
                .minimumScaleFactor(0.8)
                .padding(.top, isCompact ? theme.gap / 3 : 0)
                #if os(tvOS)
                .focusSection()
                #endif
        }
        .frame(maxWidth: contentMaxWidth ?? .infinity, alignment: .leading)
        .padding(.top, bleedTop ? topInset + theme.size(.display) : theme.edgeInset)
        .padding(.horizontal, theme.edgeInset)
        .padding(.bottom, theme.edgeInset)
        .frame(maxWidth: .infinity, minHeight: totalHeight, alignment: .bottomLeading)
        .background { backdropLayer(isCompact: isCompact) }
    }

    private func backdropLayer(isCompact: Bool) -> some View {
        let topScrimMax = MultiplexTokens.Primitive.sheetScrimOpacity
        return ZStack {
            Color.clear
                .overlay {
                    AsyncImage(url: backdrop) { image in
                        image.resizable().scaledToFill()
                    } placeholder: {
                        theme.palette.surface2.color
                    }
                }
                .clipped()
                .ignoresSafeArea(edges: bleedTop ? .top : Edge.Set())
                .accessibilityHidden(true)

            // Smooth top-down scrim (0..30% height) so status bar and floating header pill
            // sit cleanly over hero artwork without any hard header bar seam.
            LinearGradient(
                stops: [
                    .init(color: theme.palette.canvas.color.opacity(topScrimMax), location: 0.0),
                    .init(color: theme.palette.canvas.color.opacity(topScrimMax * 0.45), location: 0.14),
                    .init(color: theme.palette.canvas.color.opacity(0), location: 0.30),
                ],
                startPoint: .top,
                endPoint: .bottom
            )
            .ignoresSafeArea(edges: bleedTop ? .top : Edge.Set())

            // Bottom-up scrim preserving a clear artwork window in the middle, then easing through
            // many stops so the artwork melts into pure canvas with no visible band or seam.
            LinearGradient(
                stops: bottomFadeStops(isCompact: isCompact),
                startPoint: .top,
                endPoint: .bottom
            )
        }
        .allowsHitTesting(false)
    }

    /// Eased bottom fade (opacity ramps along a smooth curve) ending in opaque canvas.
    /// Compact heroes start the fade higher because the title block sits closer to the artwork.
    private func bottomFadeStops(isCompact: Bool) -> [Gradient.Stop] {
        let maxOpacity = MultiplexTokens.Primitive.heroScrimOpacity
        let locations: [CGFloat] = isCompact ? [0.30, 0.46, 0.62, 0.78, 0.88] : [0.36, 0.52, 0.68, 0.82, 0.90]
        let ramp: [Double] = [0, 0.18, 0.45, 0.78, 1]
        let canvas = theme.palette.canvas.color
        var stops: [Gradient.Stop] = []
        for (location, weight) in zip(locations, ramp) {
            stops.append(Gradient.Stop(color: canvas.opacity(maxOpacity * weight), location: location))
        }
        stops.append(Gradient.Stop(color: canvas, location: 1))
        return stops
    }
}
#endif
