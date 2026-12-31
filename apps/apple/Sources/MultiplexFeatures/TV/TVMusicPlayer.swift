#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The song that plays, large, with its bar and Previous, Play, Next and Repeat. Back leaves it playing.
struct TVMusicPlayer: View {
    @State private var scrubMs: UInt64?
    @State private var scrubSteps = 0
    @FocusState private var focus: Focus?
    @Environment(AppModel.self) private var app
    @Environment(\.dismiss) private var dismiss
    @Environment(\.multiplexTheme) private var theme

    private enum Focus: Hashable { case bar, play }

    private static let scrubSettle = Duration.milliseconds(600)
    /// Presses move ten seconds, and faster the longer they go on.
    private static func stepMs(after steps: Int) -> UInt64 { steps < 5 ? 10_000 : steps < 12 ? 30_000 : 60_000 }

    var body: some View {
        let song = app.player.queue?.current
        TVScreen {
            if let song {
                TVAmbient(url: app.backdrop(ItemTile.artworkPath(for: song, shape: .album)))
                    // The title and the bar stand on it.
                    .overlay { theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.heroScrimOpacity) }
                HStack(spacing: TVFrame.gap * 3) {
                    MultiplexTileArt(
                        artwork: app.artwork(ItemTile.artworkPath(for: song, shape: .album), width: TVFrame.still * 1.5, aspect: MultiplexTile.Shape.album.aspect),
                        shape: .album
                    )
                    .frame(width: TVFrame.still * 1.25)
                    .accessibilityHidden(true)
                    VStack(alignment: .leading, spacing: theme.gap * 1.5) {
                        names(song)
                        bar
                        transport
                        if let problem = app.player.failure {
                            Text(problem.message)
                                .font(theme.font(.caption))
                                .foregroundStyle(theme.palette.warning.color)
                        }
                    }
                }
                .padding(.horizontal, TVFrame.inset)
                .frame(width: TVFrame.screenWidth, height: TVFrame.screenHeight)
            }
        }
        .defaultFocus($focus, .play)
        .onPlayPauseCommand { app.togglePlay() }
        // The last song is over, or a video took its place.
        .onChange(of: song?.playable == .audio, initial: true) { _, plays in if !plays { dismiss() } }
        .task(id: scrubMs) {
            guard let target = scrubMs else { return }
            try? await Task.sleep(for: Self.scrubSettle)
            guard !Task.isCancelled else { return }
            app.seek(to: target)
            scrubMs = nil
            scrubSteps = 0
        }
    }

    private func names(_ song: MediaItem) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(song.title)
                .font(theme.font(.display))
                .foregroundStyle(theme.palette.textPrimary.color)
                .lineLimit(2)
                .accessibilityAddTraits(.isHeader)
            if let line = song.queueLine {
                Text(line)
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .lineLimit(1)
            }
        }
    }

    private var bar: some View {
        Button { app.togglePlay() } label: {
            TVScrubber(
                reading: .title(positionMs: scrubMs ?? app.player.controller.state.positionMs, durationMs: app.player.durationMs ?? 0),
                isScrubbing: scrubMs != nil
            )
        }
        .buttonStyle(TVBareStyle())
        .focused($focus, equals: .bar)
        .onMoveCommand { direction in
            guard direction == .left || direction == .right, let durationMs = app.player.durationMs else { return }
            let from = scrubMs ?? app.player.controller.state.positionMs
            let step = Self.stepMs(after: scrubSteps)
            scrubSteps += 1
            scrubMs = direction == .left ? from - min(from, step) : min(durationMs, from + step)
        }
        .accessibilityLabel("Position")
        .focusSection()
    }

    private var transport: some View {
        let state = app.player.controller.state
        let repeatMode = app.player.queue?.repeatMode ?? .off
        return HStack(spacing: theme.gap / 2) {
            Button("Previous", systemImage: "backward.fill") { app.player.previous() }
            Button { app.togglePlay() } label: {
                Label {
                    Text(state.isUnderWay ? "Pause" : "Play")
                } icon: {
                    if state.status == .loading { ProgressView() } else { Image(systemName: state.isUnderWay ? "pause.fill" : "play.fill") }
                }
            }
            .focused($focus, equals: .play)
            Button("Next", systemImage: "forward.fill") { app.player.next() }
                .disabled(app.player.queue.map { $0.upNext.isEmpty && $0.repeatMode == .off } ?? true)
            Button("Repeat: \(repeatMode.label)", systemImage: repeatMode == .one ? "repeat.1" : "repeat") { app.player.cycleRepeat() }
                .opacity(repeatMode == .off ? MultiplexTokens.Primitive.sheetScrimOpacity : 1)
        }
        .buttonStyle(TVActionStyle())
        .focusSection()
    }
}
#endif
