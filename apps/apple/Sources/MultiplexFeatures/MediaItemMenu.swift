#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import SwiftUI

/// The actions behind `…` on every card and details page, in v1's order.
///
/// Takes the model as a value: menus and toolbars can render before the environment reaches them.
struct MediaItemMenu: View {
    let app: AppModel
    let item: MediaItem
    /// The item's own page has a watched button beside this menu, so only cards and rows list Mark Watched.
    var onOwnPage = false

    /// Channels, collections and people have nothing to act on.
    static func applies(to item: MediaItem) -> Bool {
        ["movie", "show", "season", "episode", "clip", "artist", "album", "track", "photo"].contains(item.type)
    }

    #if os(tvOS)
    /// A remote steps through every row, so ones that cannot be used are left out, and so are the
    /// ones an item's own page has as buttons beside this menu.
    private var showsUnavailable: Bool { false }
    private var repeatsPageButtons: Bool { !onOwnPage }
    /// The side panel also holds the whole summary, which the page cuts at three lines.
    private var hasInfo: Bool { item.media?.isEmpty == false || item.summary?.isEmpty == false }
    #else
    private var showsUnavailable: Bool { true }
    private var repeatsPageButtons: Bool { true }
    private var hasInfo: Bool { item.media?.isEmpty == false }
    #endif

    private var isVideo: Bool { ["movie", "show", "season", "episode", "clip"].contains(item.type) }

    var body: some View {
        if isVideo, repeatsPageButtons {
            Button(WatchTogetherCopy.title, systemImage: "person.2") { app.inviteToWatch(item) }
        }
        let canQueue = app.canQueue(item)
        if item.type != "photo", item.type != "artist", canQueue || showsUnavailable {
            Button("Play Next", systemImage: "text.line.first.and.arrowtriangle.forward") {
                Task { await app.enqueue(item, next: true) }
            }
            .disabled(!canQueue)
            Button("Add to Queue", systemImage: "text.append") {
                Task { await app.enqueue(item, next: false) }
            }
            .disabled(!canQueue)
        }
        if PlexPlaylist.kind(for: item) != nil {
            Button("Add to Playlist", systemImage: "text.badge.plus") { app.router.sheet = .playlist(item) }
        }
        if app.canWatchlist(item), repeatsPageButtons {
            let isOn = app.isOnWatchlist(item)
            Button(isOn ? "Remove from Watchlist" : "Add to Watchlist", systemImage: isOn ? "bookmark.slash" : "bookmark") {
                Task { await app.toggleWatchlist(item) }
            }
            .disabled(app.watchlistChangeInFlight != nil)
        }
        if item.tracksWatchedState, !item.isWatched, !onOwnPage {
            Button("Mark Watched", systemImage: "checkmark") {
                Task { await app.setWatched(true, for: item) }
            }
        }
        if item.tracksWatchedState, item.hasWatchProgress {
            Button("Mark Unwatched", systemImage: "eye.slash") {
                Task { await app.setWatched(false, for: item) }
            }
        }
        DownloadMenuItems(app: app, item: item)
        if hasInfo || showsUnavailable {
            Button("Get Info", systemImage: "info.circle") { app.router.sheet = .info(item) }
                .disabled(!hasInfo)
        }
        if app.continueWatching.contains(where: { $0.ratingKey == item.ratingKey }) {
            Button("Remove from Continue Watching", systemImage: "xmark.circle") {
                Task { await app.removeFromContinueWatching(item) }
            }
        }
    }
}

/// Download, its progress, or what to do with a finished one.
private struct DownloadMenuItems: View {
    let app: AppModel
    let item: MediaItem

    var body: some View {
        let entry = app.downloads.entry(for: item.ratingKey, serverMachineIdentifier: app.server?.machineIdentifier)
        switch entry?.status {
        case let .preparing(progress)?, let .downloading(progress)?:
            Button("Cancel Download (\(Int((progress * 100).rounded()))%)", systemImage: "stop.circle") {
                if let entry { app.downloads.cancelDownload(key: entry.key) }
            }
        case .completed?:
            Button("Play Download", systemImage: "arrow.down.circle.fill") {
                if let entry { app.playDownloaded(entry) }
            }
            Button("Remove Download", systemImage: "trash", role: .destructive) {
                if let entry { app.downloads.deleteDownload(key: entry.key) }
            }
        case .failed?, nil:
            if item.playable == .video || item.playable == .audio, let server = app.server {
                Button(entry == nil ? "Download" : "Retry Download", systemImage: "arrow.down.circle") {
                    app.downloads.startDownload(item, server: server, context: app.context)
                }
            }
        }
    }
}
#endif
