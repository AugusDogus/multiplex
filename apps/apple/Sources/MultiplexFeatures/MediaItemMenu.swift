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
    /// The item's own page has buttons for Watch Together and watched beside this menu, so only cards and rows list those.
    var onOwnPage = false

    /// Channels, collections and people have nothing to act on.
    static func applies(to item: MediaItem) -> Bool {
        ["movie", "show", "season", "episode", "clip", "artist", "album", "track", "photo"].contains(item.type)
    }

    /// Whether a room can be made for `item`: itself, or what Play starts on a show or season.
    static func canWatchTogether(_ item: MediaItem) -> Bool {
        ["movie", "show", "season", "episode", "clip"].contains(item.type)
    }

    #if os(tvOS)
    /// A remote steps through every row, so the ones an item's own page has as buttons beside this
    /// menu are left out.
    private var repeatsPageButtons: Bool { !onOwnPage }
    /// The side panel also holds the whole summary, which the page cuts at three lines.
    private var hasInfo: Bool { item.media?.isEmpty == false || item.summary?.isEmpty == false }
    #else
    private var repeatsPageButtons: Bool { true }
    private var hasInfo: Bool { item.media?.isEmpty == false }
    #endif

    var body: some View {
        if Self.canWatchTogether(item), !onOwnPage {
            Button(WatchTogetherCopy.title, systemImage: "person.2") { app.inviteToWatch(item) }
        }
        // Without something like it playing there is no queue to join.
        if app.canQueue(item) {
            Button("Play Next", systemImage: "text.line.first.and.arrowtriangle.forward") {
                Task { await app.enqueue(item, next: true) }
            }
            Button("Add to Queue", systemImage: "text.append") {
                Task { await app.enqueue(item, next: false) }
            }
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
        switch item.markOffered(onOwnPage: onOwnPage) {
        case .watched?:
            Button("Mark Watched", systemImage: "checkmark") { Task { await app.setWatched(true, for: item) } }
        case .unwatched?:
            Button("Mark Unwatched", systemImage: "eye.slash") { Task { await app.setWatched(false, for: item) } }
        case nil:
            EmptyView()
        }
        DownloadMenuItems(app: app, item: item)
        if hasInfo {
            Button("Get Info", systemImage: "info.circle") { app.router.sheet = .info(item) }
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
        case let .queued(progress)?, let .preparing(progress)?, let .downloading(progress)?:
            Button("Cancel Download (\(Int((progress * 100).rounded(.down)))%)", systemImage: "stop.circle") {
                if let entry { app.downloads.deleteDownload(key: entry.key) }
            }
        case .completed?:
            Button("Play Download", systemImage: "arrow.down.circle.fill") {
                if let entry { app.playDownloaded(entry) }
            }
            Button("Delete Download", systemImage: "trash", role: .destructive) {
                if let entry { app.downloads.deleteDownload(key: entry.key) }
            }
        case .failed?:
            Button("Resume Download", systemImage: "arrow.down.circle") {
                if let entry { app.downloads.retryDownload(key: entry.key) }
            }
        case .removed?:
            Button("Download Again", systemImage: "arrow.down.circle") {
                if let entry { app.downloads.retryDownload(key: entry.key) }
            }
        case nil:
            if item.playable == .video || item.playable == .audio, let server = app.server {
                Button("Download", systemImage: "arrow.down.circle") {
                    app.downloads.startDownload(item, server: server)
                }
            }
        }
    }
}
#endif
