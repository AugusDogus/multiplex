#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import SwiftUI

/// "Mark Watched" and "Mark Unwatched", each shown only when it would change something, so a
/// partly watched item offers both. Hosts style them (glass, icon only, menu rows).
struct WatchedStateButtons: View {
    let item: MediaItem
    let onSet: (Bool) -> Void

    var body: some View {
        if !item.isWatched {
            Button("Mark Watched", systemImage: "checkmark") { onSet(true) }
        }
        if item.hasWatchProgress {
            Button("Mark Unwatched", systemImage: "eye.slash") { onSet(false) }
        }
    }
}

/// The actions every movie, show and episode shares, for context menus and the hero's More menu.
struct MediaItemActions: View {
    let app: AppModel
    let item: MediaItem
    let details: () -> Void
    let invite: () -> Void
    var inContinueWatching = false
    /// Runs after Plex saves a change, for screens holding their own copy of `item`.
    var onChange: @MainActor () async -> Void = {}

    var body: some View {
        Button("Details", systemImage: "info.circle", action: details)
        if item.playable == .video {
            Button(WatchTogetherCopy.title, systemImage: "person.2.fill", action: invite)
        }
        WatchedStateButtons(item: item) { watched in
            Task {
                if await app.setWatched(watched, for: item) { await onChange() }
            }
        }
        if inContinueWatching {
            Button("Remove from Continue Watching", systemImage: "xmark.circle") {
                Task {
                    if await app.removeFromContinueWatching(item) { await onChange() }
                }
            }
        }
    }
}

/// Context menu for a tile: touch and hold on iPhone and iPad, press and hold on Apple TV.
/// Items Plex keeps no watched state for (music, photos, Live TV) get none.
private struct MediaItemMenu: ViewModifier {
    let item: MediaItem
    let details: () -> Void
    let invite: () -> Void
    let inContinueWatching: Bool
    let onChange: @MainActor () async -> Void
    @Environment(AppModel.self) private var app

    func body(content: Content) -> some View {
        if item.tracksWatchedState {
            content.contextMenu {
                MediaItemActions(
                    app: app,
                    item: item,
                    details: details,
                    invite: invite,
                    inContinueWatching: inContinueWatching,
                    onChange: onChange
                )
            }
        } else {
            content
        }
    }
}

extension View {
    func mediaItemMenu(
        _ item: MediaItem,
        details: @escaping () -> Void,
        invite: @escaping () -> Void,
        inContinueWatching: Bool = false,
        onChange: @escaping @MainActor () async -> Void = {}
    ) -> some View {
        modifier(MediaItemMenu(
            item: item,
            details: details,
            invite: invite,
            inContinueWatching: inContinueWatching,
            onChange: onChange
        ))
    }
}
#endif
