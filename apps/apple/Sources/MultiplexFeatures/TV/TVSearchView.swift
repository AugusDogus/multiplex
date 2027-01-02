#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Search across every connected server, with the system's keyboard, dictation and phone entry. Before anybody types,
/// the page has what was searched for last and the categories of a few libraries.
struct TVSearchView: View {
    @State private var query = ""
    @State private var state = SearchState.idle
    @FocusState private var isBelowField: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    private enum SearchState {
        case idle
        case searching
        case found(SearchResults)
        case failed(Problem)
    }

    private struct SearchKey: Equatable {
        let query: String
        let servers: [String]
    }

    /// Lets typing settle before asking every server.
    private static let settle = Duration.milliseconds(300)

    private var trimmed: String { query.trimmingCharacters(in: .whitespacesAndNewlines) }

    var body: some View {
        ScrollView {
            LazyVStack(alignment: .leading, spacing: theme.gap) {
                switch state {
                case .idle:
                    if !app.recent.isEmpty { recent }
                    browse
                case .searching:
                    TVSkeletonShelves(captions: 2, takesFocus: false)
                case let .failed(problem):
                    LoadFailure(problem: problem.after("The search did not work.")) { Task { await search() } } shapes: { TVSkeletonShelves(captions: 2, takesFocus: false) }
                case let .found(results):
                    if results.isEmpty { message("No results for \"\(trimmed)\".") }
                    ForEach(results.sectionsAbovePeople) { shelf(of: $0) }
                    if !results.people.isEmpty {
                        TVShelf("People", items: results.people) { person in
                            TVPersonTile(
                                name: person.name, detail: person.libraries.joined(separator: " · "),
                                photo: app.artwork(person.thumb, width: TVFrame.avatar * displayScale, aspect: MultiplexTokens.Primitive.tileAlbum, from: person.server)
                            ) {
                                app.remember(search: query)
                                app.open(person)
                            }
                        }
                    }
                    ForEach(results.sectionsBelowPeople) { shelf(of: $0) }
                    let unexplained = results.unreachable.filter { app.watch.away == nil || $0 != app.server?.name }
                    if unexplained.count < results.unreachable.count { Color.clear.frame(height: 0).gap() }
                    if !unexplained.isEmpty {
                        message("\(unexplained.formatted(.list(type: .and))) did not answer, so its libraries are missing here.")
                    }
                }
            }
            .padding(.vertical, theme.gap)
        }
        .scrollClipDisabled()
        .ignoresSafeArea(edges: .horizontal)
        .focused($isBelowField)
        .searchable(text: $query, prompt: AppleScreenCopy.searchPrompt)
        // Back to the field first. From there the system opens the sidebar.
        .onBack(when: isBelowField) { TVFocus.goToSearchField() }
        .onSubmit(of: .search) { app.remember(search: query) }
        .task(id: SearchKey(query: trimmed, servers: app.servers.map(\.machineIdentifier))) {
            guard !trimmed.isEmpty else { return state = .idle }
            // Never show the previous query's results for this one.
            state = .searching
            try? await Task.sleep(for: Self.settle)
            // The servers are part of what starts this, so it runs again once they are known.
            guard !Task.isCancelled, !app.isWaiting else { return }
            await search()
        }
        .task(id: BrowseKey(server: app.server?.machineIdentifier, libraries: app.librariesToBrowse?.map(\.section.key), returns: app.serverReturns)) {
            let libraries = app.librariesToBrowse ?? []
            await withTaskGroup { group in
                for library in libraries { group.addTask { await library.load(.categories) } }
            }
        }
        .onChange(of: app.serverReturns) {
            let isMissing = switch state {
            case .failed: true
            case let .found(results): !results.unreachable.isEmpty
            case .idle, .searching: false
            }
            if isMissing { Task { await search() } }
        }
    }

    private func shelf(of section: SearchResults.Section) -> some View {
        TVShelf(section.group.label, items: section.results) { result in
            TVItemTile(item: result.item, shape: Self.shape(for: result.item), captioned: true, source: result.server) {
                app.remember(search: query)
                app.open(result.item, on: result.server)
            }
        }
    }

    private var recent: some View {
        VStack(alignment: .leading, spacing: theme.gap * 0.75) {
            heading(AppleScreenCopy.recent)
            ScrollView(.horizontal) {
                HStack(spacing: theme.gap / 2) {
                    ForEach(app.recent, id: \.self) { words in
                        Button(words, systemImage: "clock") { query = words }
                    }
                    Button(AppleScreenCopy.clear) { app.forgetSearches() }
                    .accessibilityLabel("Clear recent searches")
                }
                .buttonStyle(TVChipStyle())
            }
            .scrollIndicators(.hidden)
            .scrollClipDisabled()
            .contentMargins(.horizontal, TVFrame.inset, for: .scrollContent)
            .focusSection()
        }
    }

    /// A few libraries' categories, a shelf each. One that has none, or could not be read, is left out.
    @ViewBuilder private var browse: some View {
        let libraries = app.librariesToBrowse
        let shown = libraries?.filter { $0.categories.isLoading || $0.categories.value?.isEmpty == false }
        if shown?.isEmpty != true {
            VStack(alignment: .leading, spacing: theme.gap) {
                heading(AppleScreenCopy.browse)
                if let shown {
                    ForEach(shown, id: \.section.key) { library in
                        if let categories = library.categories.value {
                            TVShelf(library.section.title, items: categories.toBrowse()) { category in
                                TVCategoryTile(category: category, look: .foot, width: Self.tileWidth) {
                                    guard let server = app.server else { return }
                                    library.open(category)
                                    // Not the sidebar's own page of it: Back leads here, and not every library is in there.
                                    app.router.push(.library(.section(server: server.machineIdentifier, key: library.section.key)))
                                }
                            }
                        } else {
                            tilesOnTheirWay
                        }
                    }
                } else {
                    tilesOnTheirWay
                    tilesOnTheirWay
                }
            }
        }
    }

    private struct BrowseKey: Equatable {
        let server: String?
        let libraries: [String]?
        let returns: Int
    }

    private static let tiles = 6
    private static let tileWidth = TVFrame.columnWidth(columns: 4)

    private var tilesOnTheirWay: some View {
        VStack(alignment: .leading, spacing: theme.gap * 0.75) {
            SkeletonLine(font: theme.font(.body).weight(.bold), width: TVFrame.poster)
            HStack(spacing: TVFrame.gap) {
                ForEach(0..<Self.tiles, id: \.self) { _ in TVSkeletonTile(shape: .still, width: Self.tileWidth) }
            }
        }
        .padding(.leading, TVFrame.inset)
        .frame(width: TVFrame.screenWidth, alignment: .leading)
        .clipped()
        .modifier(SkeletonLabel())
        .gap()
    }

    private func heading(_ title: String) -> some View {
        Text(title)
            .font(theme.font(.title))
            .foregroundStyle(theme.palette.textPrimary.color)
            .padding(.leading, TVFrame.inset)
            .accessibilityAddTraits(.isHeader)
    }

    /// Rows mix shows and episodes, so everything but music and photos keeps one height.
    private static func shape(for item: MediaItem) -> MultiplexTile.Shape { .hub(for: item) }

    private func search() async {
        state = .searching
        let result = await app.searchEverywhere(trimmed)
        guard !Task.isCancelled else { return }
        switch result {
        case let .success(results): state = .found(results)
        case let .failure(error): state = .failed(Problem(error))
        }
    }

    private func message(_ text: String) -> some View {
        Text(text)
            .font(theme.font(.caption))
            .foregroundStyle(theme.palette.textSecondary.color)
            .frame(maxWidth: .infinity)
            .multilineTextAlignment(.center)
            .padding(TVFrame.inset)
    }
}
#endif
