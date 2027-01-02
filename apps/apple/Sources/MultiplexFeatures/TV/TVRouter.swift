#if os(tvOS)
import MultiplexCore
import Observation

/// An entry of the Apple TV sidebar.
enum TVDestination: Hashable, Sendable {
    case profile
    case search
    case home
    case watchlist
    case library(LibraryRef)
    case allLibraries
    case downloads
}

/// Where the Apple TV app is: the sidebar entry, the pages opened under each entry, and the side
/// panel or photo over them.
@MainActor
@Observable
public final class AppRouter {
    var destination = TVDestination.home
    private var pages: [TVDestination: [AppRoute]] = [:]
    /// Shown as a side panel.
    var sheet: AppSheet?
    var lightbox: MediaItem?

    /// Focus sits on a placeholder. Whatever replaces it takes focus, or it would be lost.
    @ObservationIgnored private(set) var isFocusAwaited = false

    func awaitFocus() { isFocusAwaited = true }

    func takeAwaitedFocus() -> Bool {
        defer { isFocusAwaited = false }
        return isFocusAwaited
    }

    func path(for destination: TVDestination) -> [AppRoute] { pages[destination] ?? [] }

    func setPath(_ path: [AppRoute], for destination: TVDestination) { pages[destination] = path }

    /// Opens `route` under the current sidebar entry.
    func push(_ route: AppRoute) { pages[destination, default: []].append(route) }

    func pop() { _ = pages[destination]?.popLast() }

    /// The app model made `ref` the current library: shows it.
    func show(library ref: LibraryRef) {
        sheet = nil
        destination = ref == .downloads ? .downloads : .library(ref)
        pages[destination] = []
    }

    /// Where the viewer was when the lobby opened over it.
    @ObservationIgnored private var beforeLobby = TVDestination.home

    /// Shows the Watch Together lobby. It lives on Home, beside the room's card.
    func showLobby() {
        sheet = nil
        if !isShowingLobby { beforeLobby = destination }
        destination = .home
        if pages[.home]?.last != .lobby { pages[.home] = path(for: .home).filter { $0 != .lobby } + [.lobby] }
    }

    /// Closes the lobby, back to where it was opened from. Whoever has gone elsewhere since stays there.
    func closeLobby() {
        if isShowingLobby { destination = beforeLobby }
        pages[.home]?.removeAll { $0 == .lobby }
    }

    private var isShowingLobby: Bool { destination == .home && pages[.home]?.last == .lobby }

    /// Pages belong to the server they were opened on.
    func clearPages() {
        pages = path(for: .home).contains(.lobby) ? [.home: [.lobby]] : [:]
        lightbox = nil
    }

    func reset() {
        pages = [:]
        sheet = nil
        lightbox = nil
        destination = .home
    }
}
#endif
