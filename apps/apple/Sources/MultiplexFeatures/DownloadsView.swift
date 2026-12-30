#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Offline downloads list with progress, cancellation, retry, deletion, and direct offline playback.
public struct DownloadsView: View {
    let embedded: Bool
    let offlineMode: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init(embedded: Bool = false, offlineMode: Bool = false) {
        self.embedded = embedded
        self.offlineMode = offlineMode
    }

    public var body: some View {
        if embedded {
            content
        } else {
            NavigationStack {
                content
            }
        }
    }

    private var visibleEntries: [DownloadEntry] {
        offlineMode ? app.downloads.completedEntries : app.downloads.entries
    }

    private var content: some View {
        Group {
            if visibleEntries.isEmpty {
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
            } else {
                List {
                    if offlineMode {
                        Section {
                            Label("Offline mode. Resume progress syncs automatically when you reconnect.", systemImage: "wifi.slash")
                                .font(theme.font(.caption))
                                .foregroundStyle(theme.palette.textSecondary.color)
                        }
                    }
                    ForEach(visibleEntries) { entry in
                        downloadRow(entry)
                    }
                }
                .contentMargins(.top, theme.gap, for: .scrollContent)
            }
        }
        .navigationTitle(offlineMode ? "Offline Downloads" : "Downloads")
    }

    private func downloadRow(_ entry: DownloadEntry) -> some View {
        HStack(spacing: theme.gap) {
            VStack(alignment: .leading, spacing: theme.gap / 4) {
                Text(entry.item.title)
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(1)
                if let subtitle = rowSubtitle(for: entry) {
                    Text(subtitle)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(1)
                }
                statusLabel(for: entry)
            }
            Spacer(minLength: 0)
            switch entry.status {
            case .queued, .preparing, .downloading:
                Button { app.downloads.deleteDownload(key: entry.key) } label: {
                    Image(systemName: "xmark.circle")
                        .modifier(FingerSized())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Cancel the download of \(entry.item.title)")
            case .completed:
                Button("Play", systemImage: "play.fill") {
                    app.playDownloaded(entry)
                }
                .labelStyle(.iconOnly)
                .multiplexButton(prominent: true, shape: .circle)
                deleteButton(for: entry)
            case .failed, .removed:
                Button { app.downloads.retryDownload(key: entry.key) } label: {
                    Image(systemName: "arrow.clockwise").modifier(FingerSized())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Try Again")
                deleteButton(for: entry)
            }
        }
    }

    private func deleteButton(for entry: DownloadEntry) -> some View {
        Button(role: .destructive) { app.downloads.deleteDownload(key: entry.key) } label: {
            Image(systemName: "trash").modifier(FingerSized())
        }
        .buttonStyle(.plain)
        .accessibilityLabel("Delete the download of \(entry.item.title)")
    }

    private func rowSubtitle(for entry: DownloadEntry) -> String? {
        var parts: [String] = []
        if let meta = entry.item.heroMetadataLine {
            parts.append(meta)
        }
        if let serverName = entry.serverName, !serverName.isEmpty {
            parts.append(serverName)
        }
        return parts.isEmpty ? nil : parts.joined(separator: " · ")
    }

    @ViewBuilder
    private func statusLabel(for entry: DownloadEntry) -> some View {
        switch entry.status {
        case let .queued(progress), let .preparing(progress), let .downloading(progress):
            VStack(alignment: .leading, spacing: theme.gap / 4) {
                // Nothing to measure yet: an empty bar would read as one that is stuck.
                if progress > 0 { ProgressView(value: progress) }
                Text(app.standing(of: entry))
                    .font(theme.font(.caption).monospacedDigit())
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
        case let .completed(_, byteCount):
            let sizeText = ByteCountFormatter.string(fromByteCount: byteCount, countStyle: .file)
            if !entry.item.isShortSong, let offline = app.downloads.offlineProgress(for: entry.key), offline.durationMs > 0 {
                let pct = min(100, Int((Double(offline.positionMs) / Double(offline.durationMs) * 100).rounded()))
                Text(offline.isAtEnd ? "Watched offline · \(sizeText)" : "Resume \(pct)% · \(sizeText)")
                    .font(theme.font(.caption).monospacedDigit())
                    .foregroundStyle(theme.palette.syncActive.color)
            } else {
                Text("Ready offline · \(sizeText)")
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.syncActive.color)
            }
        case .failed, .removed:
            Text(app.standing(of: entry))
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.warning.color)
        }
    }
}

/// A lone icon, with room for a finger around it.
private struct FingerSized: ViewModifier {
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        content
            .font(theme.font(.body))
            .frame(width: 44, height: 44)
            .contentShape(Rectangle())
    }
}
#endif
