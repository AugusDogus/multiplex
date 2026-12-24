#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// What plays now and what follows. A row plays when pressed; its button takes it out.
struct QueueList: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        if let queue = app.player.queue {
            VStack(alignment: .leading, spacing: theme.gap * 0.7) {
                heading("Now Playing")
                QueueRow(item: queue.current)
                heading("Up Next")
                if queue.upNext.isEmpty {
                    Text("Nothing is queued. Add more with Play Next or Add to Queue in an item's menu.")
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                } else {
                    // The same title can be queued twice, so a row is its place in the queue.
                    ForEach(Array(queue.upNext.enumerated()), id: \.offset) { offset, item in
                        HStack(spacing: theme.gap / 2) {
                            Button { app.player.playQueued(at: offset) } label: {
                                QueueRow(item: item).contentShape(Rectangle())
                            }
                            .multiplexPressStyle()
                            .accessibilityHint("Plays it now")
                            Button { app.player.removeQueued(at: offset) } label: {
                                Image(systemName: "xmark")
                                    .font(theme.font(.overline).weight(.semibold))
                                    .foregroundStyle(theme.palette.textSecondary.color)
                                    .frame(width: 44, height: 44)
                                    .contentShape(Rectangle())
                            }
                            .multiplexPressStyle()
                            .accessibilityLabel("Remove \(item.title) from the queue")
                        }
                    }
                }
            }
            .padding(.horizontal, theme.gap * 1.2)
        }
    }

    private func heading(_ text: String) -> some View {
        Text(text)
            .font(theme.font(.body).weight(.semibold))
            .foregroundStyle(theme.palette.textPrimary.color)
            .accessibilityAddTraits(.isHeader)
    }
}

private struct QueueRow: View {
    let item: MediaItem
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let isMusic = item.playable == .audio
        let aspect = isMusic ? MultiplexTokens.Primitive.tileAlbum : MultiplexTokens.Primitive.tileStill
        let height = theme.gap * 2.6
        let width = height * CGFloat(aspect.ratio)
        HStack(spacing: theme.gap * 0.7) {
            AsyncImage(url: app.artwork(ItemTile.artworkPath(for: item, shape: isMusic ? .album : .still), width: width * displayScale, aspect: aspect)) { image in
                image.resizable().scaledToFill()
            } placeholder: {
                theme.palette.surface3.color
            }
            .frame(width: width, height: height)
            .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
            VStack(alignment: .leading, spacing: 0) {
                Text(item.title)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textPrimary.color)
                if let line = item.queueLine {
                    Text(line)
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            .lineLimit(1)
            Spacer(minLength: 0)
        }
        .accessibilityElement(children: .combine)
    }
}
#endif
