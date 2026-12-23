#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// What an Apple TV Home shelf's header opens.
enum TVLibraryDestination: Hashable, Sendable {
    case kind(MediaKind)
    case downloads

    static let liveTV = TVLibraryDestination.kind(.liveTV)

    init(kind: MediaKind) { self = .kind(kind) }

    var title: String {
        switch self {
        case let .kind(kind): kind.label
        case .downloads: "Downloads"
        }
    }
}

struct TVLibraryDestinationView: View {
    let destination: TVLibraryDestination
    let reveal: (MediaItem) -> Void

    var body: some View {
        switch destination {
        case .kind(.liveTV): LiveTVView(embedded: true)
        case .kind(.photos): PhotosView(embedded: true, onOpenAlbum: reveal)
        case let .kind(kind): TVLibraryGrid(kind: kind, reveal: reveal)
        case .downloads: DownloadsView(embedded: true)
        }
    }
}

/// Poster grid for every library of one kind, under an item count and sort menu. Multiple
/// libraries get quiet section headers.
struct TVLibraryGrid: View {
    let kind: MediaKind
    let reveal: (MediaItem) -> Void
    @State private var sort = LibrarySort.recentlyAdded
    @State private var inviteItem: MediaItem?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let libraries = app.libraries(of: kind)
        let shape = ItemTile.shape(for: kind)
        let columns = [GridItem(.adaptive(minimum: theme.posterWidth), spacing: theme.gap, alignment: .top)]

        ScrollView {
            LazyVStack(alignment: .leading, spacing: theme.gap) {
                Group {
                    if !libraries.isEmpty {
                        sortBar(itemCount: libraries.reduce(0) { $0 + $1.items.count })
                    }
                    ForEach(libraries) { library in
                        VStack(alignment: .leading, spacing: theme.gap / 2) {
                            if libraries.count > 1 {
                                Text(library.section.title)
                                    .font(theme.font(.body).weight(.bold))
                                    .foregroundStyle(theme.palette.textPrimary.color)
                                    .accessibilityAddTraits(.isHeader)
                            }
                            LazyVGrid(columns: columns, alignment: .leading, spacing: theme.gap * 0.75) {
                                ForEach(sort.sorted(library.items)) { item in
                                    ItemTile(item: item, shape: shape) {
                                        reveal(item)
                                    }
                                    .mediaItemMenu(item, details: { reveal(item) }, invite: { inviteItem = item })
                                }
                            }
                        }
                    }
                    if libraries.isEmpty {
                        Text("No \(kind.label) libraries on \(app.server?.name ?? "this server").")
                            .font(theme.font(.body))
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                .padding(.horizontal, theme.edgeInset)
            }
            .padding(.top, theme.gap)
            .padding(.bottom, theme.gap / 2)
        }
        .refreshable { await app.refresh() }
        .navigationTitle(kind.label)
        .multiplexSheet(isPresented: Binding(get: { inviteItem != nil }, set: { if !$0 { inviteItem = nil } })) {
            if let item = inviteItem {
                WatchTogetherInviteSheet(item: item, dismiss: { inviteItem = nil })
                    .environment(app)
            }
        }
    }

    private func sortBar(itemCount: Int) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: theme.gap / 2) {
            Text(MediaFormat.itemCount(itemCount))
                .font(theme.font(.caption).monospacedDigit())
                .foregroundStyle(theme.palette.textSecondary.color)
            Spacer(minLength: 0)
            Menu {
                Picker("Sort", selection: $sort) {
                    ForEach(LibrarySort.allCases, id: \.self) { option in
                        Text(option.label).tag(option)
                    }
                }
            } label: {
                HStack(spacing: theme.gap / 4) {
                    Text(sort.label)
                    Image(systemName: "chevron.down")
                        .font(theme.font(.overline).weight(.semibold))
                }
                .font(theme.font(.caption).weight(.semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .contentShape(Rectangle())
            }
            .accessibilityLabel("Sort by \(sort.label)")
        }
    }
}
#endif
