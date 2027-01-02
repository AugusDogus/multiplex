#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import Observation
import UIKit

/// Primary navigation tabs on iPhone/iPad (3 primary tabs + 1 detached Search tab). `you` is a
/// button in the tab bar: it opens the account drawer and is never the selected tab.
public enum AppTab: Hashable, Sendable {
    case home
    case library
    case you
    case search
}

/// A list someone put together: a collection or a playlist.
enum CuratedList: Hashable, Sendable {
    case collection(PlexCollection)
    case playlist(PlexPlaylist)

    var title: String {
        switch self {
        case let .collection(collection): collection.title
        case let .playlist(playlist): playlist.title
        }
    }

    var typeLabel: String {
        switch self {
        case .collection: "Collection"
        case .playlist: "Playlist"
        }
    }

    var coverPath: String? {
        switch self {
        case let .collection(collection): collection.thumb ?? collection.art
        case let .playlist(playlist): playlist.composite ?? playlist.thumb
        }
    }

    /// Plex draws a playlist's cover from the four in it, which makes a square.
    var coverShape: MultiplexTile.Shape {
        switch self {
        case .collection: .poster
        case .playlist: .album
        }
    }

    /// The playlist, when it holds films and episodes. Those list as rows.
    var films: PlexPlaylist? {
        if case let .playlist(playlist) = self, playlist.kind == .video { playlist } else { nil }
    }

    /// What its cover shows until there is one.
    var symbol: String {
        switch self {
        case .collection: "square.stack"
        case let .playlist(playlist): playlist.kind == .audio ? "music.note.list" : "list.and.film"
        }
    }

    /// Only a collection has art of its own; behind a playlist its cover would be stretched over the page.
    var backdropPath: String? {
        switch self {
        case let .collection(collection): collection.art ?? collection.thumb
        case .playlist: nil
        }
    }
}

/// A member of a cast, as their page needs them.
struct Person: Hashable, Sendable {
    let id: String
    let name: String
    let thumb: String?

    /// `nil` when the server has no number for them, and so nothing to list.
    init?(_ credit: MediaTag) {
        guard let id = credit.personID else { return nil }
        self.id = id
        name = credit.tag
        thumb = credit.thumb
    }

    /// Somebody search found; `nil` for a director, whom servers list by library only.
    init?(_ found: PersonResult) {
        guard let id = found.personID else { return nil }
        self.id = id
        name = found.name
        thumb = found.thumb
    }

    /// Said when a server lists nothing for somebody it named.
    func nothing(on server: String?) -> String { "\(server ?? "This server") has nothing with \(name) in it." }
}

/// A page a tab's navigation stack can show.
enum AppRoute: Hashable, Sendable {
    case item(MediaItem)
    case hub(title: String, key: String)
    case curated(CuratedList)
    case person(Person)
    case lobby
    case watchlist
    /// What a library of the current server has in one category.
    case category(LibrarySection, LibraryCategory)
    #if os(tvOS)
    /// A library opened from All Libraries.
    case library(LibraryRef)
    #else
    case downloads
    case liveTV
    #endif
}

/// A sheet over whichever page is showing. One at a time, presented by the shell.
enum AppSheet: Hashable, Identifiable, Sendable {
    case account
    case libraries
    case continueWatching(MediaItem)
    case invite(MediaItem)
    case roomInvite
    case info(MediaItem)
    case playlist(MediaItem)
    /// The account's servers, while the current one does not answer.
    case servers
    #if os(tvOS)
    case playback
    case about
    /// The account's servers, to open another.
    case switchServer
    #else
    /// The song that plays, large, and what follows it.
    case queue
    #endif

    var id: AppSheet { self }
}

#if os(iOS)
/// Where the iPhone and iPad app is: the selected tab, each tab's pages, and what is presented.
@MainActor
@Observable
public final class AppRouter {
    private(set) var tab: AppTab = .home
    var home: [AppRoute] = []
    var library: [AppRoute] = []
    var search: [AppRoute] = []
    var sheet: AppSheet?
    var lightbox: MediaItem?
    /// Search was pressed and leads to its first page, which opens the keyboard once for it.
    var isSearchPressed = false

    /// Selects a tab; You opens the account drawer and leaves the current tab selected.
    func select(_ next: AppTab) {
        if next == .search, search.isEmpty { isSearchPressed = true }
        if next == .you {
            sheet = .account
        } else {
            tab = next
        }
    }

    /// Opens `route` in the selected tab.
    func push(_ route: AppRoute) {
        switch tab {
        case .home, .you: home.append(route)
        case .library: library.append(route)
        case .search:
            // Coming back to a field that was left in use, the system would open the keyboard again.
            UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
            search.append(route)
        }
    }

    /// Opens a place that belongs to no tab over where the viewer is, unless they are there.
    func show(_ place: AppRoute) {
        sheet = nil
        let last = switch tab {
        case .home, .you: home.last
        case .library: library.last
        case .search: search.last
        }
        if last != place { push(place) }
    }

    /// The app model made `ref` the current library: shows it.
    func show(library ref: LibraryRef) {
        library = []
        sheet = nil
        select(.library)
    }

    /// Where the viewer was when the lobby opened over it.
    @ObservationIgnored private var beforeLobby = AppTab.home

    /// Shows the Watch Together lobby. It lives on Home, beside the room's card.
    func showLobby() {
        sheet = nil
        if !isShowingLobby { beforeLobby = tab == .you ? .home : tab }
        tab = .home
        if home.last != .lobby { home = home.filter { $0 != .lobby } + [.lobby] }
    }

    /// Closes the lobby, back to where it was opened from. Whoever has gone elsewhere since stays there.
    func closeLobby() {
        if isShowingLobby { tab = beforeLobby }
        home.removeAll { $0 == .lobby }
    }

    private var isShowingLobby: Bool { tab == .home && home.last == .lobby }

    /// Pages belong to the server they were opened on.
    func clearPages() {
        home.removeAll { $0 != .lobby }
        library = []
        search = []
        lightbox = nil
    }

    func reset() {
        home = []
        library = []
        search = []
        lightbox = nil
        sheet = nil
        tab = .home
    }
}
#endif
#endif
