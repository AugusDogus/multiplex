#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// One photo, full screen.
struct PhotoLightboxView: View {
    let photo: MediaItem
    let close: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        GeometryReader { proxy in
            let aspect = proxy.size.width >= proxy.size.height
                ? MultiplexTokens.Primitive.lightboxWide
                : MultiplexTokens.Primitive.lightboxStandard
            AsyncImage(url: app.artwork(photo.firstPart?.part.key ?? photo.thumb, width: proxy.size.width * displayScale, aspect: aspect)) { image in
                image.resizable().scaledToFit()
            } placeholder: {
                ProgressView()
            }
            .frame(width: proxy.size.width, height: proxy.size.height)
        }
        .background(theme.palette.canvas.color.ignoresSafeArea())
        .overlay(alignment: .topTrailing) {
            Button("Close", systemImage: "xmark", action: close)
                .labelStyle(.iconOnly)
                .multiplexGlassButton()
                .padding(theme.edgeInset)
        }
        .accessibilityLabel(photo.title)
        #if os(tvOS)
        .onExitCommand(perform: close)
        #endif
    }
}
#endif
