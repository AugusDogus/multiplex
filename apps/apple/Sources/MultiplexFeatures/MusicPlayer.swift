#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The song that plays, large: its cover, where it is, Previous, Play, Next and Repeat, and what follows.
struct MusicPlayer: View {
    let dismiss: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        VStack(spacing: theme.gap * 1.2) {
            if let song = app.player.queue?.current, song.playable == .audio {
                VStack(spacing: theme.gap * 0.8) {
                    cover(song)
                    names(song)
                    if let problem = app.player.failure { failure(problem) }
                    position
                    transport
                }
                .padding(.horizontal, theme.gap * 1.2)
            }
            QueueList()
        }
        // The last song is over, or a video took its place.
        .onChange(of: app.player.queue?.current.playable == .audio, initial: true) { _, plays in if !plays { dismiss() } }
    }

    private func cover(_ song: MediaItem) -> some View {
        let width = theme.vh(30)
        return PagePoster(path: ItemTile.artworkPath(for: song, shape: .album), width: width, shape: .album, symbol: "music.note")
    }

    private func names(_ song: MediaItem) -> some View {
        VStack(spacing: 0) {
            Text(song.title)
                .font(theme.font(.title))
                .foregroundStyle(theme.palette.textPrimary.color)
                .lineLimit(2)
                .accessibilityAddTraits(.isHeader)
            if let line = song.queueLine {
                Text(line)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .lineLimit(1)
            }
        }
        .multilineTextAlignment(.center)
    }

    private func failure(_ problem: Problem) -> some View {
        VStack(spacing: theme.gap / 2) {
            Text(problem.message)
                .font(theme.font(.overline))
                .foregroundStyle(theme.palette.warning.color)
                .multilineTextAlignment(.center)
            Button(ReachCopy.tryAgain, systemImage: "arrow.clockwise") { app.player.retryCurrent() }
                .font(theme.font(.overline))
                .multiplexButton()
        }
    }

    private var position: some View {
        let positionMs = app.player.controller.state.positionMs
        let durationMs = app.player.durationMs ?? 0
        return Scrubber(positionMs: positionMs, durationMs: durationMs, onSeek: { app.seek(to: $0) }, onDrag: {})
    }

    private var transport: some View {
        let state = app.player.controller.state
        let repeatMode = app.player.queue?.repeatMode ?? .off
        return HStack(spacing: theme.gap) {
            // As wide as Repeat, so that Play stands in the middle.
            Color.clear.frame(width: 44, height: 44)
            control("Previous", "backward.fill") { app.player.previous() }
            Button { app.togglePlay() } label: {
                Group {
                    if state.status == .loading {
                        ProgressView().tint(theme.palette.onAccent.color)
                    } else {
                        Image(systemName: state.isUnderWay ? "pause.fill" : "play.fill")
                    }
                }
                .font(theme.font(.title))
                .foregroundStyle(theme.palette.onAccent.color)
                .frame(width: 64, height: 64)
                .background(theme.palette.accent.color, in: Circle())
            }
            .multiplexPressStyle()
            .accessibilityLabel(state.isUnderWay ? "Pause" : "Play")
            control("Next", "forward.fill") { app.player.next() }
                .disabled(app.player.queue.map { $0.upNext.isEmpty && $0.repeatMode == .off } ?? true)
            control("Repeat", repeatMode == .one ? "repeat.1" : "repeat", isOn: repeatMode != .off) { app.player.cycleRepeat() }
                .accessibilityValue(repeatMode.label)
        }
    }

    private func control(_ label: String, _ symbol: String, isOn: Bool = true, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .font(theme.font(.body))
                .foregroundStyle(isOn ? theme.palette.textPrimary.color : theme.palette.textTertiary.color)
                .frame(width: 44, height: 44)
                .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .accessibilityLabel(label)
    }
}
#endif
