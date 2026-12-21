#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Full-bleed featured item: backdrop, smooth top-down and bottom-up canvas scrims, title,
/// summary and glass actions. When `bleedTop` is true, artwork and the top-down scrim extend
/// seamlessly behind the status bar and floating header with zero hard horizontal seam.
public struct MultiplexHero<Actions: View>: View {
    let title: String
    let overline: String?
    let summary: String?
    let backdrop: URL?
    let bleedTop: Bool
    let actions: Actions
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    public init(
        title: String,
        overline: String? = nil,
        summary: String? = nil,
        backdrop: URL?,
        bleedTop: Bool = false,
        @ViewBuilder actions: () -> Actions
    ) {
        self.title = title
        self.overline = overline
        self.summary = summary
        self.backdrop = backdrop
        self.bleedTop = bleedTop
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
        let topScrimMax = MultiplexTokens.Primitive.sheetScrimOpacity
        let bottomScrimMax = MultiplexTokens.Primitive.heroScrimOpacity

        ZStack(alignment: .bottomLeading) {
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
            .allowsHitTesting(false)

            // Bottom-up scrim preserving a clear artwork window in the middle while melting
            // seamlessly into the canvas beneath the title, summary, and actions.
            LinearGradient(
                stops: [
                    .init(color: theme.palette.canvas.color.opacity(0), location: 0.36),
                    .init(color: theme.palette.canvas.color.opacity(bottomScrimMax * 0.55), location: 0.68),
                    .init(color: theme.palette.canvas.color.opacity(bottomScrimMax), location: 0.86),
                    .init(color: theme.palette.canvas.color, location: 1.0),
                ],
                startPoint: .top,
                endPoint: .bottom
            )
            .allowsHitTesting(false)

            VStack(alignment: .leading, spacing: theme.gap / 2) {
                if let overline, !overline.isEmpty {
                    Text(overline)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(1)
                }
                Text(title)
                    .font(theme.font(.display))
                    .lineLimit(2)
                    .accessibilityAddTraits(.isHeader)
                if let summary, !summary.isEmpty {
                    Text(summary)
                        .font(theme.font(.body))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(isCompact ? 2 : 3)
                }
                HStack(spacing: theme.gap / 2) { actions }
                    #if os(tvOS)
                    .focusSection()
                    #endif
            }
            .frame(maxWidth: contentMaxWidth ?? .infinity, alignment: .leading)
            .padding(.top, bleedTop ? topInset + theme.size(.display) : theme.edgeInset)
            .padding(.horizontal, theme.edgeInset)
            .padding(.bottom, theme.edgeInset)
        }
        .frame(height: totalHeight)
        .frame(maxWidth: .infinity)
    }
}
#endif
