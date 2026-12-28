#if os(iOS) || os(tvOS)
import MultiplexCore
import Observation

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
}

/// A page a tab's navigation stack can show.
enum AppRoute: Hashable, Sendable {
    case item(MediaItem)
    case hub(title: String, key: String)
    case curated(CuratedList)
    case lobby
    #if os(tvOS)
    /// A library opened from All Libraries.
    case library(LibraryRef)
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
    case playback
    case about
    #if os(iOS)
    /// What plays after the current track.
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

    /// Selects a tab; You opens the account drawer and leaves the current tab selected.
    func select(_ next: AppTab) {
        if next == .you {
            sheet = .account
            // The tab bar has already moved to You. Unless the selection follows it there and back,
            // SwiftUI leaves this tab's stack detached, and the next page in it gets no environment.
            let current = tab
            tab = .you
            Task { if tab == .you { tab = current } }
        } else {
            tab = next
        }
    }

    /// Opens `route` in the selected tab.
    func push(_ route: AppRoute) {
        switch tab {
        case .home, .you: home.append(route)
        case .library: library.append(route)
        case .search: search.append(route)
        }
    }

    /// The app model made `ref` the current library: shows it.
    func show(library ref: LibraryRef) {
        library = []
        sheet = nil
        select(.library)
    }

    /// Shows the Watch Together lobby. It lives on Home, beside the room's card.
    func showLobby() {
        sheet = nil
        tab = .home
        if home.last != .lobby { home = home.filter { $0 != .lobby } + [.lobby] }
    }

    func closeLobby() {
        home.removeAll { $0 == .lobby }
    }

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
