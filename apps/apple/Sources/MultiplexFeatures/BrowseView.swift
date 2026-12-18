#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Hero plus shelves for Movies, TV Shows or Music, with drill-in details.
public struct BrowseView: View {
    let kind: MediaKind
    @State private var path: [MediaItem] = []
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init(kind: MediaKind) {
        self.kind = kind
    }

    public var body: some View {
        NavigationStack(path: $path) {
            ScrollView {
                LazyVStack(alignment: .leading, spacing: theme.gap) {
                    let libraries = app.libraries(of: kind)
                    let all = libraries.flatMap(\.items)
                    if let featured = all.first(where: { $0.art != nil }) ?? all.first {
                        FeaturedHero(item: featured, reveal: { reveal($0) })
                    }
                    let resume = all.filter { ($0.viewOffset ?? 0) > 0 }
                    if !resume.isEmpty {
                        shelf("Continue", resume)
                    }
                    ForEach(libraries) { library in
                        shelf(library.section.title, library.items)
                    }
                    if libraries.isEmpty {
                        Text("No \(kind.label) libraries on \(app.server?.name ?? "this server").")
                            .font(theme.font(.body))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .padding(theme.edgeInset)
                    }
                }
            }
            .refreshable { await app.refresh() }
            .navigationDestination(for: MediaItem.self) { item in DetailView(item: item, reveal: { reveal($0) }) }
            .navigationTitle(kind.label)
            #if os(iOS)
            .scrollEdgeEffectStyle(.soft, for: .top)
            .toolbarTitleDisplayMode(.inlineLarge)
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    MultiplexLogo(size: theme.size(.title))
                        .foregroundStyle(theme.palette.textPrimary.color)
                }
            }
            #endif
        }
    }

    private func reveal(_ item: MediaItem) {
        path.append(item)
    }

    private func shelf(_ title: String, _ items: [MediaItem]) -> some View {
        MultiplexShelf(title, items: items) { item in
            ItemTile(item: item, shape: ItemTile.shape(for: kind)) { reveal(item) }
        }
    }
}

struct FeaturedHero: View {
    let item: MediaItem
    let reveal: (MediaItem) -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let height = theme.vh(MultiplexTokens.Primitive.heroHeightVh)
        let aspect = MultiplexTokens.Primitive.heroBackdrop
        MultiplexHero(
            title: item.title,
            overline: item.year.map(String.init),
            summary: item.summary,
            backdrop: app.artwork(item.art ?? item.thumb, width: height * CGFloat(aspect.ratio) * displayScale, aspect: aspect)
        ) {
            if item.playable != nil {
                Button("Play", systemImage: "play.fill") { app.play(item) }
                    .multiplexGlassButton(prominent: true)
                Button("Watch Together", systemImage: "person.2.fill") {
                    Task { await app.room.start(watching: item) }
                }
                .multiplexGlassButton()
            }
            if item.playable == nil {
                Button("Open", systemImage: "chevron.right") { reveal(item) }
                    .multiplexGlassButton()
            }
        }
    }
}

/// Item detail: shows drill into seasons and episodes, artists and albums into tracks.
struct DetailView: View {
    let item: MediaItem
    let reveal: (MediaItem) -> Void
    @State private var children: [MediaItem] = []
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        ScrollView {
            LazyVStack(alignment: .leading, spacing: theme.gap) {
                FeaturedHero(item: item, reveal: reveal)
                if children.contains(where: { $0.type == "track" }) {
                    TrackList(tracks: children)
                } else if !children.isEmpty {
                    MultiplexShelf(childTitle, items: children) { child in
                        if child.playable != nil {
                            ItemTile(item: child, shape: child.type == "episode" ? .still : .poster) { app.play(child) }
                        } else {
                            ItemTile(item: child, shape: child.type == "album" ? .album : .poster) { reveal(child) }
                        }
                    }
                }
            }
        }
        .navigationTitle(item.title)
        .task(id: item.ratingKey) {
            guard item.playable == nil else { return }
            children = await app.children(of: item)
        }
    }

    private var childTitle: String {
        switch item.type {
        case "show": "Seasons"
        case "season": "Episodes"
        case "artist": "Albums"
        default: "More"
        }
    }
}

struct TrackList: View {
    let tracks: [MediaItem]
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            ForEach(tracks) { track in
                Button {
                    app.play(track, queue: tracks)
                } label: {
                    HStack(spacing: theme.gap) {
                        Text(track.index.map(String.init) ?? "·")
                            .font(theme.font(.caption).monospacedDigit())
                            .foregroundStyle(theme.palette.textTertiary.color)
                        Text(track.title).font(theme.font(.body)).lineLimit(1)
                        Spacer()
                        if app.player.current?.ratingKey == track.ratingKey {
                            Image(systemName: "speaker.wave.2.fill").foregroundStyle(theme.palette.accent.color)
                        }
                    }
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal, theme.edgeInset)
    }
}
#endif
