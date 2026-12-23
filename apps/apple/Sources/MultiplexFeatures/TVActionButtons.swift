#if os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Reusable download action button for movie details and episode rows.
struct DownloadActionButton: View {
    let item: MediaItem
    let iconOnly: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    init(item: MediaItem, iconOnly: Bool = false) {
        self.item = item
        self.iconOnly = iconOnly
    }

    private var shape: MultiplexButtonShape { iconOnly ? .circle : .capsule }

    var body: some View {
        if let entry = app.downloads.entry(for: item.ratingKey, serverMachineIdentifier: app.server?.machineIdentifier) {
            switch entry.status {
            case let .preparing(progress), let .downloading(progress):
                Button {
                    app.downloads.cancelDownload(key: entry.key)
                } label: {
                    if iconOnly {
                        Label("Cancel download", systemImage: "stop.circle")
                            .labelStyle(.iconOnly)
                    } else {
                        Label("\(Int((progress * 100).rounded()))%", systemImage: "stop.circle")
                    }
                }
                .multiplexButton(shape: shape)
            case .completed:
                Menu {
                    Button("Play Offline", systemImage: "play.fill") {
                        app.playDownloaded(entry)
                    }
                    Button("Remove Download", systemImage: "trash", role: .destructive) {
                        app.downloads.deleteDownload(key: entry.key)
                    }
                } label: {
                    if iconOnly {
                        Label("Downloaded", systemImage: "checkmark.circle.fill")
                            .labelStyle(.iconOnly)
                    } else {
                        Label("Downloaded", systemImage: "checkmark.circle.fill")
                    }
                }
                .multiplexButton(shape: shape)
            case .failed:
                Button {
                    if let server = app.server {
                        app.downloads.startDownload(item, server: server, context: app.context)
                    }
                } label: {
                    if iconOnly {
                        Label("Retry download", systemImage: "arrow.clockwise.circle")
                            .labelStyle(.iconOnly)
                    } else {
                        Label("Retry Download", systemImage: "arrow.clockwise.circle")
                    }
                }
                .multiplexButton(shape: shape)
            }
        } else if item.firstPart != nil, item.playable == .video || item.playable == .audio, let server = app.server {
            Button {
                app.downloads.startDownload(item, server: server, context: app.context)
            } label: {
                if iconOnly {
                    Label("Download", systemImage: "arrow.down.circle")
                        .labelStyle(.iconOnly)
                } else {
                    Label("Download", systemImage: "arrow.down.circle")
                }
            }
            .multiplexButton(shape: shape)
        }
    }
}

/// Adds or removes a movie or show on the account's Plex Watchlist. Hidden for items Discover
/// cannot match (no Plex agent GUID, or not a movie or show).
struct WatchlistToggleButton: View {
    let item: MediaItem
    @Environment(AppModel.self) private var app

    var body: some View {
        if app.canWatchlist(item) {
            let isOn = app.isOnWatchlist(item)
            let hint: String = isOn ? "Removes it from your Plex Watchlist" : "Saves it to your Plex Watchlist"
            Button(isOn ? "On Watchlist" : "Watchlist", systemImage: isOn ? "bookmark.fill" : "bookmark") {
                Task { await app.toggleWatchlist(item) }
            }
            .multiplexButton()
            .disabled(app.watchlistChangeInFlight != nil)
            .accessibilityLabel(isOn ? "On Watchlist" : "Add to Watchlist")
            .accessibilityHint(hint)
        }
    }
}

/// Adds a playable item to an existing playlist of its kind, or to a new one.
struct PlaylistMenu: View {
    let item: MediaItem
    @State private var isNaming = false
    @State private var newTitle = ""
    @Environment(AppModel.self) private var app

    var body: some View {
        if let kind = PlexPlaylist.kind(for: item) {
            Menu {
                ForEach(app.playlists(of: kind).filter { !$0.smart }) { playlist in
                    Button(playlist.title, systemImage: "list.bullet") {
                        Task { await app.add(item, to: playlist) }
                    }
                }
                Button("New Playlist", systemImage: "plus") {
                    newTitle = item.title
                    isNaming = true
                }
            } label: {
                Label("Add to Playlist", systemImage: "text.badge.plus")
            }
            .multiplexButton()
            .alert("New Playlist", isPresented: $isNaming) {
                TextField("Playlist name", text: $newTitle)
                Button("Create") {
                    let title = newTitle
                    Task { await app.createPlaylist(titled: title, with: item) }
                }
                .disabled(newTitle.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                Button("Cancel", role: .cancel) {}
            } message: {
                Text("\"\(item.title)\" will be its first item.")
            }
        }
    }
}

/// Poster tile for a Watchlist title.
struct TVWatchlistPoster: View {
    let title: String
    let subtitle: String?
    let artworkPath: String?
    let action: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let width = MultiplexTile.width(for: .poster, theme: theme)
        MultiplexTile(
            title: title,
            subtitle: subtitle,
            artwork: app.artwork(artworkPath, width: width * displayScale, aspect: MultiplexTile.Shape.poster.aspect),
            shape: .poster,
            action: action
        )
    }
}

/// A Discover Watchlist entry on Home. Opens the matching library item when the current server
/// has one; otherwise it reads as not in your libraries.
struct WatchlistTile: View {
    let entry: WatchlistItem
    let open: (MediaItem) -> Void
    @Environment(AppModel.self) private var app

    var body: some View {
        let local = app.libraryItem(for: entry)
        let subtitle: String? = local == nil ? "Not in your libraries" : entry.year.map { String($0) }
        TVWatchlistPoster(
            title: entry.title,
            subtitle: subtitle,
            artworkPath: local?.thumb ?? entry.thumb
        ) {
            if let local { open(local) }
        }
        .contextMenu {
            if let local {
                Button("Details", systemImage: "info.circle") { open(local) }
            }
            Button("Remove from Watchlist", systemImage: "bookmark.slash") {
                Task { await app.removeFromWatchlist(entry) }
            }
        }
    }
}
#endif
