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
                if let overline {
                    Text(overline.uppercased())
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.accent.color)
                }
                Text(title)
                    .font(theme.font(.display))
                    .lineLimit(2)
                    .accessibilityAddTraits(.isHeader)
                if let summary {
                    Text(summary)
                        .font(theme.font(.body))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(3)
                }
                HStack(spacing: theme.gap / 2) { actions }
                    #if os(tvOS)
                    .focusSection()
                    #endif
            }
            .frame(maxWidth: theme.vh(MultiplexTokens.Primitive.heroHeightVh) * CGFloat(MultiplexTokens.Primitive.heroBackdrop.ratio)
                * CGFloat(MultiplexTokens.Primitive.heroLogoMaxWidthPct / 100), alignment: .leading)
            .padding(theme.edgeInset)
        }
        .frame(height: theme.vh(MultiplexTokens.Primitive.heroHeightVh))
        .frame(maxWidth: .infinity)
    }
}
#endif
