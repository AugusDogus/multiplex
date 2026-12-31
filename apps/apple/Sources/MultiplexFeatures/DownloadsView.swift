#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// What this device has downloaded, or is downloading: a press plays it without the server.
struct DownloadsView: View {
    /// Only what can be played, while nobody is there to open or fetch anything from.
    var isOffline = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let entries = isOffline ? app.downloads.completedEntries : app.downloads.entries
        let grid = CardLayout.grid(for: .poster, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        Group {
            if entries.isEmpty {
                nothing
            } else {
                ScrollView {
                    VStack(alignment: .leading, spacing: theme.gap) {
                        if isOffline {
                            Label("Offline mode. Resume progress syncs automatically when you reconnect.", systemImage: "wifi.slash")
                                .font(theme.font(.caption))
                                .foregroundStyle(theme.palette.textSecondary.color)
                        }
                        LazyVGrid(columns: grid.columns, alignment: .leading, spacing: theme.gap) {
                            ForEach(entries) { DownloadCard(entry: $0, width: grid.width ?? theme.posterWidth, isOffline: isOffline) }
                        }
                    }
                    .padding(.horizontal, theme.edgeInset)
                    .padding(.vertical, theme.gap / 2)
                }
            }
        }
        .navigationTitle(isOffline ? "Offline Downloads" : "Downloads")
    }

    private var nothing: some View {
        VStack(spacing: theme.gap / 2) {
            Image(systemName: "arrow.down.circle")
                .font(theme.font(.display))
                .foregroundStyle(theme.palette.textTertiary.color)
            Text("No Offline Downloads")
                .font(theme.font(.title))
            Text("Download movies or episodes from their details page to watch without a connection.")
                .font(theme.font(.body))
                .foregroundStyle(theme.palette.textSecondary.color)
                .multilineTextAlignment(.center)
        }
        .padding(theme.edgeInset)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

/// A download's poster. A press plays a finished one, tries a failed one again, and opens the page of one on its way.
private struct DownloadCard: View {
    let entry: DownloadEntry
    let width: CGFloat
    let isOffline: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let server = app.server(of: entry)
        MultiplexTile(
            title: entry.item.detailTitle,
            subtitle: line,
            subtitleLines: entry.isComplete ? 1 : 2,
            artwork: app.artwork(entry.item.posterPath, width: width * displayScale, aspect: MultiplexTile.Shape.poster.aspect, from: server),
            shape: .poster,
            progress: app.progress(of: entry),
            width: width
        ) {
            if entry.isComplete {
                app.playDownloaded(entry)
            } else if entry.status.isFailed {
                app.downloads.retryDownload(key: entry.key)
            } else if let server {
                app.open(entry.item, on: server)
            }
        }
        .accessibilityHint(entry.isComplete ? "Plays it" : entry.status.isFailed ? "Tries again" : "Opens its page")
        .overlay(alignment: .top) {
            if entry.status.isFailed {
                Color.clear
                    .aspectRatio(CGFloat(MultiplexTile.Shape.poster.aspect.ratio), contentMode: .fit)
                    .overlay { CardMenuLabel(symbol: "arrow.clockwise") }
                    .allowsHitTesting(false)
                    .accessibilityHidden(true)
            }
        }
        .overlay(alignment: .topTrailing) {
            if entry.status.progress != nil {
                Button { app.downloads.deleteDownload(key: entry.key) } label: { CardMenuLabel(symbol: "xmark") }
                    .buttonStyle(.plain)
                    .accessibilityLabel("Cancel the download of \(entry.item.title)")
            } else {
                Menu { choices(server) } label: { CardMenuLabel() }
                    .accessibilityLabel("More actions for \(entry.item.title)")
            }
        }
    }

    private var line: String {
        switch entry.status {
        case let .completed(_, byteCount): entry.item.downloadLine(byteCount: byteCount)
        case .failed: "Download failed"
        case .queued, .preparing, .downloading, .removed: app.standing(of: entry)
        }
    }

    @ViewBuilder private func choices(_ server: VerifiedServer?) -> some View {
        if entry.isComplete {
            Button("Play", systemImage: "play.fill") { app.playDownloaded(entry) }
        } else {
            // The whole reason, which has no room under a poster.
            Section(app.standing(of: entry)) {
                Button("Try Again", systemImage: "arrow.clockwise") { app.downloads.retryDownload(key: entry.key) }
            }
        }
        if !isOffline, entry.item.playable != .audio, let server {
            Button("Details", systemImage: "info.circle") { app.open(entry.item, on: server) }
        }
        Button("Delete Download", systemImage: "trash", role: .destructive) { app.downloads.deleteDownload(key: entry.key) }
    }
}
#endif
