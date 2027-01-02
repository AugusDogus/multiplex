#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Home: open Watch Together rooms, Continue Watching, what is on now, then the server's own hubs under Plex's titles.
struct TVHomeView: View {
    private enum Row: Hashable {
        case resuming, onNow
        case hub(SearchHub.ID)
    }

    @State private var rows = SettledRows<Row>()
    @State private var seen: Set<Row> = []
    /// Nobody sees the page, so every row can take its place.
    @State private var isAway = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.scenePhase) private var scenePhase

    private static let onNowLimit = 16

    var body: some View {
        // Only a server that answers can say that it has nothing.
        let isServerAway = isEmpty && app.watch.away != nil
        let isWaiting = app.isWaiting || isEmpty && !app.hasHomeAnswered && !isServerAway
        TVShelfPage(
            resting: isWaiting ? nil : isEmpty ? nothingYet : app.continueWatching.first.map { app.spotlight(for: $0) },
            isLoading: isWaiting,
            failure: isServerAway ? PageFailure(problem: nil) { app.viewerAsks() } : nil
        ) {
            if isWaiting { TVSkeletonShelves(first: .still, isFirstOfAll: app.isWaiting) } else { shelves }
        }
        .onChange(of: there, initial: true) { _, now in rows.settle(now, seen: isAway ? [] : seen) }
        .onAppear { isAway = false }
        .onDisappear { leave() }
        .onChange(of: scenePhase) { if scenePhase == .background { leave() } else { isAway = false } }
        .task(id: RoomWatch(user: app.session?.user.uuid, isActive: scenePhase == .active)) {
            if scenePhase == .active { await app.room.watchRooms() }
        }
        .task(id: scenePhase == .active && !app.channels.isEmpty) {
            if scenePhase == .active, !app.channels.isEmpty { await app.keepGuideCurrent() }
        }
    }

    /// The rows under the rooms, in the order they belong in.
    private var there: [Row] {
        (app.continueWatching.isEmpty ? [] : [.resuming]) + (EpgGuide.onNow(app.guide, at: Date()).isEmpty ? [] : [.onNow])
            + app.homeHubs.map { .hub($0.id) }
    }

    private func leave() {
        isAway = true
        rows.takeAll()
    }

    @ViewBuilder private var shelves: some View {
        // These go in whenever they come: the row with focus stays where it is.
        if !app.room.rooms.isEmpty {
            TVShelf(WatchTogetherCopy.title, items: app.room.rooms) { TVRoomTile(room: $0) }
        }
        ForEach(rows.shown, id: \.self) { row in
            shelf(of: row)
                .onScrollVisibilityChange(threshold: 0.01) { isSeen in
                    if isSeen { seen.insert(row) } else { seen.remove(row) }
                }
        }
    }

    @ViewBuilder private func shelf(of row: Row) -> some View {
        switch row {
        case .resuming:
            TVShelf("Continue Watching", items: app.continueWatching) { item in
                TVItemTile(item: item, shape: .still)
                    // Its own page is where a press leads. Music that plays has the button to itself.
                    .onPlayPauseCommand(perform: app.player.current == nil ? { play(item) } : nil)
            }
        case .onNow:
            TimelineView(.everyMinute) { context in
                let onNow = Array(EpgGuide.onNow(app.guide, at: context.date).prefix(Self.onNowLimit))
                if !onNow.isEmpty {
                    TVShelf("On Now", items: onNow, onSeeAll: openGuide) { TVAiringTile(airing: $0, now: context.date) }
                }
            }
        case let .hub(id):
            if let hub = app.homeHubs.first(where: { $0.id == id }) { TVHubShelf(hub: hub) }
        }
    }

    private var isEmpty: Bool { app.room.rooms.isEmpty && app.continueWatching.isEmpty && app.homeHubs.isEmpty }

    private var nothingYet: TVSpotlight {
        TVSpotlight(
            title: app.server?.name ?? "Home",
            summary: "Nothing here yet. Add something in Plex and it shows up here."
        )
    }

    private func play(_ item: MediaItem) {
        Task {
            if let target = await app.playTarget(for: item) { app.play(target.episode, episodeQueue: target.season) }
        }
    }

    private func openGuide() {
        guard let server = app.server else { return }
        app.openLibrary(.liveTV(server: server.machineIdentifier))
    }
}

/// An open Watch Together room: what it plays and who is in it.
private struct TVRoomTile: View {
    let room: Room
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    private static let maxAvatars = 5

    var body: some View {
        let media = app.room.media(for: room)
        let people = WatchTogetherCopy.participantsSummary(for: room.users)
        TVTile(
            label: [media?.item.detailTitle ?? room.title, people].joined(separator: ", "),
            artwork: app.artwork(media?.item.backdropPath, width: TVFrame.still * displayScale, aspect: MultiplexTile.Shape.still.aspect, from: media?.server),
            shape: .still,
            badge: .together,
            activity: app.room.joiningRoomID == room.id ? WatchTogetherCopy.joining : nil,
            spotlight: spotlight(media, people: people),
            action: join
        ) {
            Color.clear.overlay(alignment: .bottomLeading) { avatars.padding(theme.gap / 2) }
        }
        .accessibilityHint("Opens this Watch Together room")
        .contextMenu {
            Button("Join", systemImage: "play.fill", action: join)
            Button("Remove", systemImage: "trash", role: .destructive) {
                Task { await app.room.remove(room) }
            }
        }
    }

    private func spotlight(_ media: RoomModel.Media?, people: String) -> TVSpotlight {
        var spotlight = media.map { app.spotlight(for: $0.item, on: $0.server) }
            ?? TVSpotlight(title: room.title.isEmpty ? WatchTogetherCopy.title : room.title)
        spotlight.facts.insert(people, at: 0)
        return spotlight
    }

    private var avatars: some View {
        let size = theme.gap * 2
        return HStack(spacing: -size * 0.3) {
            ForEach(room.users.prefix(Self.maxAvatars)) { user in
                PersonAvatar(name: user.title, url: app.photo(ofUser: user.id), size: size)
                    .overlay { Circle().strokeBorder(MultiplexTokens.dark.canvas.color, lineWidth: theme.hairline * 3) }
            }
        }
    }

    /// Presses while a join is running are ignored; disabling the tiles would throw focus away.
    private func join() {
        guard !app.room.isConnecting else { return }
        if app.room.room?.id == room.id { return app.router.showLobby() }
        Task { await app.room.join(room.id) }
    }
}

/// What the account wants to watch, in the menu.
struct TVWatchlistPage: View {
    @Environment(AppModel.self) private var app

    var body: some View {
        let problem = app.watchlist.isEmpty && !app.isWatchlistKnown ? app.watchlistProblem : nil
        let isLoading = app.watchlist.isEmpty && !app.isWatchlistKnown && problem == nil
        TVGridPage(
            title: AppleScreenCopy.watchlist, isLoading: isLoading,
            notice: problem.map { .failure(PageFailure(problem: $0) { Task { await app.refreshWatchlist() } }) }
                ?? (app.watchlist.isEmpty && !isLoading ? .message(AppleScreenCopy.watchlistEmpty) : nil),
            resting: app.watchlist.first.flatMap(app.libraryItem(for:)).map { app.spotlight(for: $0) }
        ) {
            EmptyView()
        } trailing: {
            EmptyView()
        } content: {
            if isLoading { TVSkeletonCells() }
            ForEach(app.watchlist) { TVWatchlistTile(entry: $0) }
        }
        .task(id: app.serverReturns) { await app.refreshWatchlist() }
    }
}

/// A Watchlist title. Opens the matching library item when the current server has one.
private struct TVWatchlistTile: View {
    let entry: WatchlistItem
    @Environment(AppModel.self) private var app
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let local = app.libraryItem(for: entry)
        let width = TVFrame.columnWidth()
        TVTile(
            label: entry.title,
            artwork: app.artwork(local?.thumb ?? entry.thumb, width: width * displayScale, aspect: MultiplexTile.Shape.poster.aspect),
            shape: .poster,
            width: width,
            caption: TVCaption(title: entry.title, detail: (local == nil ? app.watchlistNote(on: entry).short : nil) ?? entry.year.map(String.init)),
            spotlight: local.map { app.spotlight(for: $0) } ?? TVSpotlight(
                title: entry.title,
                facts: [entry.year.map(String.init), app.watchlistNote(on: entry).short].compactMap { $0 }
            )
        ) {
            if let local {
                app.open(local)
            } else {
                app.presentNotice(app.watchlistNote(on: entry).full)
            }
        }
        .contextMenu {
            if let local {
                MediaItemMenu(app: app, item: local)
            } else {
                Button("Remove from Watchlist", systemImage: "bookmark.slash") {
                    Task { await app.removeFromWatchlist(entry) }
                }
            }
        }
    }
}

/// A program on now. Tuning can take over ten seconds, so the tile shows it.
private struct TVAiringTile: View {
    let airing: EpgAiring
    let now: Date
    @Environment(AppModel.self) private var app
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        TVTile(
            label: airing.title,
            artwork: app.artwork(airing.artworkPaths.first, width: TVFrame.still * displayScale, aspect: MultiplexTile.Shape.still.aspect),
            shape: .still,
            progress: airing.progress(at: now),
            badge: .live,
            activity: app.tuning == airing.channelIdentifier ? "Tuning" : nil,
            spotlight: app.spotlight(for: airing, at: now)
        ) {
            Task { await app.watch(airing) }
        }
    }
}

extension AppModel {
    /// A program as a title block: its channel, how long is left or when it starts, then the usual.
    func spotlight(for airing: EpgAiring, at now: Date) -> TVSpotlight {
        let channel = channels.first { $0.id == airing.channelIdentifier }?.displayName
        var spotlight = spotlight(for: airing.item)
        spotlight.facts = [channel, airing.timing(at: now), airing.item.episodeCode, airing.item.contentRating].compactMap { $0 }
        return spotlight
    }
}
#endif
