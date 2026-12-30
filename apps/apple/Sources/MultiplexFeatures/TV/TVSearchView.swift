#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Search across every connected server, with the system's keyboard, dictation and phone entry.
struct TVSearchView: View {
    @State private var query = ""
    @State private var state = SearchState.idle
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
                    message("Search every library on \(serverNames).")
                case .searching:
                    TVSkeletonShelf().focusable(false)
                case let .failed(problem):
                    LoadFailure(problem: problem.after("The search did not work.")) { Task { await search() } } shapes: { TVSkeletonShelf().focusable(false) }
                case let .found(results):
                    if results.isEmpty { message("No results for \"\(trimmed)\".") }
                    ForEach(results.sectionsAbovePeople) { shelf(of: $0) }
                    if !results.people.isEmpty {
                        TVShelf("People", items: results.people) { person in
                            TVPersonTile(
                                name: person.name, detail: person.libraries.joined(separator: " · "),
                                photo: app.artwork(person.thumb, width: TVFrame.avatar * displayScale, aspect: MultiplexTokens.Primitive.tileAlbum, from: person.server)
                            ) { app.open(person) }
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
        .searchable(text: $query, prompt: AppleScreenCopy.searchPrompt)
        .task(id: SearchKey(query: trimmed, servers: app.servers.map(\.machineIdentifier))) {
            guard !trimmed.isEmpty else { return state = .idle }
            // Never show the previous query's results for this one.
            state = .searching
            try? await Task.sleep(for: Self.settle)
            guard !Task.isCancelled else { return }
            await search()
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
            TVItemTile(item: result.item, shape: Self.shape(for: result.item), captioned: true, source: result.server)
        }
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

    private var serverNames: String {
        app.servers.isEmpty ? "your Plex servers" : app.servers.map(\.name).formatted(.list(type: .and))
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
