#if os(iOS)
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
                            .font(theme.font(.caption))
                            .lineLimit(1)
                        Spacer()
                        if app.player.current?.ratingKey == track.ratingKey {
                            Image(systemName: "speaker.wave.2.fill").foregroundStyle(theme.palette.accent.color)
                        }
                    }
                    .frame(minHeight: 44)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .contextMenu { MediaItemMenu(app: app, item: track) }
            }
        }
        .padding(.horizontal, theme.edgeInset)
    }
}
#endif
