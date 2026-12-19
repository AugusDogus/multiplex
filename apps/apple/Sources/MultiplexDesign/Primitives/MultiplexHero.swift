#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Full-bleed featured item: backdrop, canvas scrim, title, summary and glass actions.
public struct MultiplexHero<Actions: View>: View {
    let title: String
    let overline: String?
    let summary: String?
    let backdrop: URL?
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
        @ViewBuilder actions: () -> Actions
    ) {
        self.title = title
        self.overline = overline
        self.summary = summary
        self.backdrop = backdrop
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
        let height = theme.heroHeight(isCompact: isCompact)
        let contentMaxWidth: CGFloat? = isCompact
            ? nil
            : height * CGFloat(MultiplexTokens.Primitive.heroBackdrop.ratio)
                * CGFloat(MultiplexTokens.Primitive.heroLogoMaxWidthPct / 100)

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
                .accessibilityHidden(true)
            LinearGradient(
                colors: [
                    .clear,
                    theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.heroScrimOpacity),
                    theme.palette.canvas.color,
                ],
                startPoint: .top,
                endPoint: .bottom
            )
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
            .padding(theme.edgeInset)
        }
        .frame(height: height)
        .frame(maxWidth: .infinity)
    }
}
#endif
