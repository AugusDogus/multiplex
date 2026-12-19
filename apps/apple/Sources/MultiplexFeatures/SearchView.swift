#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Global Plex search across Movies, TV Shows, Episodes, Music, Photos and Live TV.
public struct SearchView: View {
    @State private var query = ""
    @State private var hubs: [SearchHub] = []
    @State private var isSearching = false
    @State private var path: [MediaItem] = []
    @State private var lightbox: MediaItem?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init() {}

    public var body: some View {
        NavigationStack(path: $path) {
            ScrollView {
                LazyVStack(alignment: .leading, spacing: theme.gap) {
                    let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
                    if trimmed.isEmpty {
                        Text("Search movies, TV shows, episodes, music and photos on \(app.server?.name ?? "your server").")
                            .font(theme.font(.body))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .padding(theme.edgeInset)
                    } else if isSearching && hubs.isEmpty {
                        ProgressView("Searching")
                            .font(theme.font(.body))
                            .padding(theme.edgeInset)
                    } else if hubs.isEmpty {
                        Text("No results for \"\(trimmed)\".")
                            .font(theme.font(.body))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .padding(theme.edgeInset)
                    } else {
                        ForEach(hubs) { hub in
                            MultiplexShelf(hub.title, items: hub.items) { item in
                                ItemTile(item: item, shape: tileShape(for: item)) {
                                    open(item)
                                }
                            }
                        }
                    }
                }
                .padding(.vertical, theme.gap)
            }
            .navigationTitle("Search")
            .searchable(text: $query, prompt: "Movies, shows, episodes, music, photos")
            .navigationDestination(for: MediaItem.self) { item in
                DetailView(item: item, reveal: { open($0) })
            }
            #if os(iOS)
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    MultiplexLogo(size: theme.size(.title))
                        .foregroundStyle(theme.palette.textPrimary.color)
                }
                ToolbarItem(placement: .topBarTrailing) {
                    ServerSwitcherMenu()
                }
            }
            #endif
        }
        .fullScreenCover(item: $lightbox) { photo in
            PhotoLightboxView(photo: photo) { lightbox = nil }
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
        .task(id: query) {
            let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !trimmed.isEmpty else {
                hubs = []
                isSearching = false
                return
            }
            isSearching = true
            try? await Task.sleep(for: .milliseconds(250))
            guard !Task.isCancelled else { return }
            hubs = await app.search(trimmed)
            isSearching = false
        }
    }

    private func open(_ item: MediaItem) {
        switch item.playable {
        case .image:
            lightbox = item
        case .audio, .live:
            app.play(item)
        case .video, nil:
            path.append(item)
        }
    }

    private func tileShape(for item: MediaItem) -> MultiplexTile.Shape {
        switch item.type {
        case "episode": .still
        case "channel": .channel
        case "artist", "album", "track": .album
        case "photo", "photoalbum": .photo
        default: .poster
        }
    }
}
#endif
