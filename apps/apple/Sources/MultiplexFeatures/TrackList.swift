#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Tracks of an album or playlist; the row playing now is marked.
struct TrackList: View {
    let tracks: [MediaItem]
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            ForEach(tracks) { track in
                Button {
                    app.play(track, queue: tracks)
                } label: {
                    HStack(spacing: theme.gap) {
                        if let number = track.index {
                            Text("\(number)")
                                .font(theme.font(.caption).monospacedDigit())
                                .foregroundStyle(theme.palette.textTertiary.color)
                        }
                        Text(track.title)
                            #if os(iOS)
                            .font(theme.font(.caption))
                            #else
                            .font(theme.font(.body))
                            #endif
                            .lineLimit(1)
                        Spacer()
                        if app.player.current?.ratingKey == track.ratingKey {
                            Image(systemName: "speaker.wave.2.fill").foregroundStyle(theme.palette.accent.color)
                        }
                    }
                    #if os(iOS)
                    .frame(minHeight: 44)
                    #endif
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                #if os(iOS)
                .contextMenu { MediaItemMenu(app: app, item: track) }
                #endif
            }
        }
        .padding(.horizontal, theme.edgeInset)
    }
}
#endif
