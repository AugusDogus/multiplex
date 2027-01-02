#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import SwiftUI

/// The actions behind `…` on every card and details page.
///
/// Takes the model as a value: menus and toolbars can render before the environment reaches them.
struct MediaItemMenu: View {
    let app: AppModel
    let item: MediaItem
    var place = MediaMenu.Place.card

    /// Whether there is nothing to offer, and so nothing to press for it.
    var isEmpty: Bool { entries.isEmpty }

    private var entries: [MediaMenu.Entry] {
        var facts = MediaMenu.Facts()
        facts.canQueue = app.canQueue(item)
        facts.isDownloaded = download != nil
        facts.isInContinueWatching = app.continueWatching.contains { $0.ratingKey == item.ratingKey }
        facts.hasInfo = item.media?.isEmpty == false
        if app.canWatchlist(item) { facts.isOnWatchlist = app.isOnWatchlist(item) }
        #if os(tvOS)
        // The side panel also holds the whole summary, which the page cuts at three lines.
        facts.hasInfo = facts.hasInfo || item.summary?.isEmpty == false
        // A remote steps through every row, so the ones an item's own page has as buttons beside this menu are left out.
        if place == .ownPage || place == .chosenInParent { facts.isOnWatchlist = nil }
        #endif
        return MediaMenu.entries(for: item, in: place, facts)
    }

    private var download: DownloadEntry? {
        app.downloads.entry(for: item.ratingKey, serverMachineIdentifier: app.server?.machineIdentifier)
    }

    var body: some View { ForEach(entries, id: \.self) { button($0) } }

    @ViewBuilder private func button(_ entry: MediaMenu.Entry) -> some View {
        switch entry {
        case .watchTogether:
            Button(WatchTogetherCopy.title, systemImage: "person.2") { app.inviteToWatch(item) }
        case .playNext:
            Button("Play Next", systemImage: "text.line.first.and.arrowtriangle.forward") { Task { await app.enqueue(item, next: true) } }
        case .addToQueue:
            Button("Add to Queue", systemImage: "text.append") { Task { await app.enqueue(item, next: false) } }
        case .addToPlaylist:
            Button("Add to Playlist", systemImage: "text.badge.plus") { app.router.sheet = .playlist(item) }
        case let .watchlist(isOn):
            Button(isOn ? "Remove from Watchlist" : "Add to Watchlist", systemImage: isOn ? "bookmark.slash" : "bookmark") {
                Task { await app.toggleWatchlist(item) }
            }
            .disabled(app.watchlistChangeInFlight != nil)
        case .mark(.watched):
            Button("Mark Watched", systemImage: "checkmark") { Task { await app.setWatched(true, for: item) } }
        case .mark(.unwatched):
            Button("Mark Unwatched", systemImage: "eye.slash") { Task { await app.setWatched(false, for: item) } }
        case let .goToShow(key):
            Button("Go to Show", systemImage: "tv") { Task { await app.open(ratingKey: key) } }
        case let .goToSeason(key):
            Button("Go to Season", systemImage: "rectangle.stack") { Task { await app.open(ratingKey: key) } }
        case .download:
            DownloadMenuItems(app: app, item: item, entry: download)
        case .info:
            Button("Get Info", systemImage: "info.circle") { app.router.sheet = .info(item) }
        case .removeFromContinueWatching:
            Button("Remove from Continue Watching", systemImage: "xmark.circle") { Task { await app.removeFromContinueWatching(item) } }
        }
    }
}

/// Download, its progress, or what to do with a finished one.
private struct DownloadMenuItems: View {
    let app: AppModel
    let item: MediaItem
    let entry: DownloadEntry?

    var body: some View {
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
