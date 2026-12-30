#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Tracks of an album or playlist; the row playing now is marked.
struct TrackList: View {
    let tracks: [MediaItem]
    /// A playlist has songs by anybody; on an album every row would only repeat the name at the top.
    var showsArtist = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 4) {
            ForEach(Array(tracks.enumerated()), id: \.offset) { offset, track in
                HStack(spacing: 0) {
                    Button { app.play(track, queue: tracks) } label: { row(track, number: showsArtist ? offset + 1 : track.index ?? offset + 1) }
                        .multiplexPressStyle()
                        .contextMenu { MediaItemMenu(app: app, item: track) }
                    Menu { MediaItemMenu(app: app, item: track) } label: {
                        Image(systemName: "ellipsis")
                            .font(theme.font(.caption))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .frame(width: 44, height: 44)
                            .contentShape(Rectangle())
                    }
                    .accessibilityLabel("More actions for \(track.title)")
                }
            }
        }
        .padding(.leading, theme.edgeInset)
        .padding(.trailing, theme.edgeInset / 2)
    }

    private func row(_ track: MediaItem, number: Int) -> some View {
        HStack(spacing: theme.gap * 0.7) {
            Group {
                if app.player.current?.ratingKey == track.ratingKey {
                    Image(systemName: "speaker.wave.2.fill")
                        .foregroundStyle(theme.palette.accent.color)
                        .accessibilityLabel("Playing")
                } else {
                    Text("\(number)").foregroundStyle(theme.palette.textTertiary.color)
                }
            }
            .font(theme.font(.overline).monospacedDigit())
            .frame(width: theme.gap * 1.3, alignment: .trailing)
            VStack(alignment: .leading, spacing: 0) {
                Text(track.title)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textPrimary.color)
                if showsArtist, let artist = track.grandparentTitle ?? track.parentTitle {
                    Text(artist)
                        .font(theme.fineFont)
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            .lineLimit(1)
            Spacer(minLength: theme.gap / 2)
            if let length = track.duration, length > 0 {
                Text(PlaybackClock.text(UInt64(max(0, length).whole)))
                    .font(theme.fineFont.monospacedDigit())
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
        }
        .frame(minHeight: 44)
        .contentShape(Rectangle())
        .accessibilityElement(children: .combine)
    }
}
#endif
