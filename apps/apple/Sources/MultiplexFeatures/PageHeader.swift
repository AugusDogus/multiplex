#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Art behind the top of a page: it runs under the navigation bar, clear at the top and gone below the header.
struct PageBackdrop: View {
    let path: String?
    /// Everything above the page: status bar, navigation bar and any banner.
    let topInset: CGFloat
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let height = theme.vh(CardLayout.isCompact(sizeClass) ? 38 : 50) + topInset
        let canvas = theme.palette.canvas.color
        Color.clear
            .frame(height: height)
            .overlay {
                Picture(url: app.artwork(
                    path,
                    pixelWidth: Int(max(CGFloat(theme.viewportWidth), height * 16 / 9) * displayScale),
                    pixelHeight: Int(height * displayScale),
                    isBackground: true
                )) { image in
                    image.resizable().scaledToFill()
                } placeholder: {
                    Color.clear
                }
            }
            .clipped()
            .overlay {
                LinearGradient(
                    stops: [
                        .init(color: canvas.opacity(0.35), location: 0),
                        .init(color: canvas.opacity(0.62), location: 0.45),
                        .init(color: canvas, location: 1),
                    ],
                    startPoint: .top,
                    endPoint: .bottom
                )
            }
            .padding(.top, -topInset)
            .accessibilityHidden(true)
    }
}

/// The poster or cover a page is about.
struct PagePoster: View {
    let path: String?
    let width: CGFloat
    let shape: MultiplexTile.Shape
    /// Stands in until the picture is there, or for good without one.
    let symbol: String
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let radius = RoundedRectangle(cornerRadius: theme.tileRadius)
        theme.palette.surface3.color
            .frame(width: width, height: width / CGFloat(shape.aspect.ratio))
            .overlay {
                Picture(url: app.artwork(path, width: width * displayScale, aspect: shape.aspect)) { image in
                    image.resizable().scaledToFill()
                } placeholder: {
                    Image(systemName: symbol)
                        .font(theme.font(.title))
                        .foregroundStyle(theme.palette.textTertiary.color)
                }
            }
            .clipShape(radius)
            .overlay { radius.strokeBorder(theme.hairlineColor, lineWidth: theme.hairline) }
            .shadow(color: MultiplexTokens.dark.canvas.color.opacity(0.4), radius: theme.gap / 2, y: theme.gap / 4)
            .accessibilityHidden(true)
    }
}

/// Play, Shuffle and Share on the page of something that holds others. Play fills what the others leave on a phone.
struct ListActions: View {
    let list: PlayList
    let isLoading: Bool
    let title: String
    let link: URL?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        HStack(spacing: theme.gap / 2) {
            if isLoading || list.first != nil {
                Button { app.play(list) } label: {
                    ActionLabel(list.playVerb, "play.fill").frame(maxWidth: CardLayout.isCompact(sizeClass) ? .infinity : nil)
                }
                .multiplexButton(prominent: true)
                .disabled(list.first == nil)
            }
            if !list.shuffles.isEmpty {
                Button { app.play(list, shuffled: true) } label: { Image(systemName: "shuffle") }
                    .multiplexButton(shape: .circle)
                    .accessibilityLabel("Shuffle")
            }
            if let link {
                ShareLink(item: link, subject: Text(title)) { ActionLabel("Share", "square.and.arrow.up") }
                    .multiplexButton()
            }
        }
        .font(theme.font(.caption).weight(.medium))
    }
}
#endif
