#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Search across every connected server. Each result names its server and type.
struct SearchView: View {
    @State private var query = ""
    @State private var state = SearchState.idle
    @FocusState private var isTyping: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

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

    /// In its usual place an iPad folds the field into a magnifying glass, beside the one just pressed.
    private var fieldPlacement: SearchFieldPlacement {
        isCompact ? .automatic : .navigationBarDrawer(displayMode: .always)
    }

    private var isCompact: Bool { CardLayout.isCompact(sizeClass) }

    private var trimmed: String { query.trimmingCharacters(in: .whitespacesAndNewlines) }

    var body: some View {
        ScrollView {
            LazyVStack(alignment: .leading, spacing: theme.gap) {
                switch state {
                case .idle:
                    message("Search every library on \(serverNames).")
                case .searching:
                    ProgressView()
                        .frame(maxWidth: .infinity)
                        .padding(theme.gap * 2)
                        .accessibilityLabel("Searching media")
                case let .failed(problem):
                    LoadFailure(problem: problem.after("The search did not work.")) { Task { await search() } } shapes: { SkeletonRows() }
                case let .found(results):
                    if results.isEmpty { message("No results for \"\(trimmed)\".") }
                    ForEach(results.sectionsAbovePeople) { section(of: $0) }
                    if !results.people.isEmpty {
                        group("People") { ForEach(results.people) { PersonRow(person: $0) } }
                    }
                    ForEach(results.sectionsBelowPeople) { section(of: $0) }
                    let unexplained = results.unreachable.filter { app.watch.away == nil || $0 != app.server?.name }
                    if unexplained.count < results.unreachable.count { Color.clear.frame(height: 0).gap() }
                    if !unexplained.isEmpty {
                        message("\(unexplained.formatted(.list(type: .and))) did not answer, so its libraries are missing here.")
                    }
                }
            }
            .padding(.vertical, theme.gap / 2)
        }
        .scrollDismissesKeyboard(.immediately)
        .navigationTitle("Search")
        .navigationBarTitleDisplayMode(.inline)
        .searchable(text: $query, placement: fieldPlacement, prompt: AppleScreenCopy.searchPrompt)
        .searchFocused($isTyping)
        // Else an iPad's tab bar is gone while typing, and with it the way to another page.
        .searchPresentationToolbarBehavior(isCompact ? .automatic : .avoidHidingContent)
        .onChange(of: app.router.tab, initial: true) { _, tab in
            // On iPhone the tab bar turns into the field and does this by itself.
            if tab == .search, app.router.search.isEmpty, !isCompact { isTyping = true }
        }
        // Clearing the field there closes the keyboard.
        .onChange(of: query) { if query.isEmpty, !isCompact { isTyping = true } }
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

    private func section(of section: SearchResults.Section) -> some View {
        group(section.group.label) { ForEach(section.results) { SearchRow(result: $0) } }
    }

    private func group(_ title: String, @ViewBuilder rows: () -> some View) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title)
                .font(theme.font(.overline))
                .foregroundStyle(theme.palette.textSecondary.color)
                .padding(.horizontal, theme.edgeInset)
                .padding(.bottom, theme.gap / 4)
                .accessibilityAddTraits(.isHeader)
            rows()
        }
    }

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
            .font(theme.font(.overline))
            .foregroundStyle(theme.palette.textSecondary.color)
            .frame(maxWidth: .infinity)
            .multilineTextAlignment(.center)
            .padding(theme.edgeInset)
    }
}

private struct SearchRow: View {
    let result: SearchResult
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let size = FoundRow<EmptyView>.artSize(theme)
        FoundRow(title: result.item.title, detail: result.detail, server: result.server.name) {
            app.open(result.item, on: result.server)
        } art: {
            theme.palette.surface3.color
                .frame(width: size, height: size)
                .overlay {
                    AsyncImage(url: app.artwork(
                        result.item.posterPath, width: size * displayScale,
                        aspect: MultiplexTokens.Primitive.tileAlbum, from: result.server
                    )) { image in
                        image.resizable().scaledToFill()
                    } placeholder: {
                        Text(result.item.typeLabel.prefix(1))
                            .font(theme.fineFont)
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius / 2))
        }
    }
}

private struct PersonRow: View {
    let person: PersonResult
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let size = FoundRow<EmptyView>.artSize(theme)
        FoundRow(title: person.name, detail: person.libraries.joined(separator: " · "), server: person.server.name) {
            app.open(person)
        } art: {
            PersonAvatar(
                name: person.name,
                url: app.artwork(person.thumb, width: size * displayScale, aspect: MultiplexTokens.Primitive.tileAlbum, from: person.server),
                size: size
            )
        }
    }
}

/// One result: its picture, what it is, and the server that has it.
private struct FoundRow<Art: View>: View {
    let title: String
    let detail: String
    let server: String
    let action: () -> Void
    @ViewBuilder let art: Art
    @Environment(\.multiplexTheme) private var theme

    static func artSize(_ theme: MultiplexTheme) -> CGFloat { theme.gap * 2.4 }

    var body: some View {
        Button(action: action) {
            HStack(spacing: theme.gap * 0.7) {
                art
                VStack(alignment: .leading, spacing: 0) {
                    Text(title)
                        .font(theme.font(.overline).weight(.medium))
                        .foregroundStyle(theme.palette.textPrimary.color)
                    if !detail.isEmpty {
                        Text(detail)
                            .font(theme.fineFont)
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                Spacer(minLength: theme.gap / 2)
                Text(server)
                    .font(theme.fineFont)
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .layoutPriority(1)
            }
            .lineLimit(1)
            .padding(.horizontal, theme.edgeInset)
            .padding(.vertical, theme.gap / 2)
            .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .accessibilityElement(children: .combine)
    }
}
#endif
