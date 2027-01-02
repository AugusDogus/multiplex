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
    /// Songs can be mixed, which the buttons say before the songs are here.
    var holdsSongs = false
    let title: String
    let link: URL?
    /// What was pressed before the list was here.
    @State private var wanted: Wanted?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        HStack(spacing: theme.gap / 2) {
            if isLoading || list.first != nil {
                Button { press(.play) } label: {
                    ActionLabel(list.playVerb, "play.fill", isBusy: wanted == .play).frame(maxWidth: CardLayout.isCompact(sizeClass) ? .infinity : nil)
                }
                .multiplexButton(prominent: true)
            }
            if !list.shuffles.isEmpty || isLoading && holdsSongs {
                Button { press(.shuffle) } label: {
                    if wanted == .shuffle { ButtonSpinner() } else { Image(systemName: "shuffle") }
                }
                .multiplexButton(shape: .circle)
                .accessibilityLabel("Shuffle")
            }
            if let link {
                ShareLink(item: link, subject: Text(title)) { ActionLabel("Share", "square.and.arrow.up") }
                    .multiplexButton()
            }
        }
        .font(theme.font(.caption).weight(.medium))
        .onChange(of: isLoading) { _, isLoading in
            if !isLoading, let wanted { start(wanted) }
        }
    }

    private enum Wanted { case play, shuffle }

    private func press(_ button: Wanted) { if isLoading, list.first == nil { wanted = button } else { start(button) } }

    private func start(_ button: Wanted) {
        wanted = nil
        app.play(list, shuffled: button == .shuffle)
    }
}
#endif
