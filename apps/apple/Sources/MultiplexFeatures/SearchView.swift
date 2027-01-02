#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Search across every connected server. Each result names its server and type. Before anybody types, the page has
/// what was searched for last and the categories of a few libraries.
struct SearchView: View {
    @State private var query = ""
    @State private var state = SearchState.idle
    /// An iPad's sidebar takes some of the screen.
    @State private var pageWidth: CGFloat = 0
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
                    if !app.recent.isEmpty { recent }
                    browse
                case .searching:
                    let art = FoundRow<EmptyView>.artSize(theme)
                    SkeletonRows(picture: CGSize(width: art, height: art), spacing: theme.gap, heading: (theme.font(.overline), theme.gap * 0.75))
                case let .failed(problem):
                    PageFailure(problem: problem.after("The search did not work.")) { Task { await search() } }
                case let .found(results):
                    if results.isEmpty { message("No results for \"\(trimmed)\".") }
                    ForEach(results.sectionsAbovePeople) { section(of: $0) }
                    if !results.people.isEmpty {
                        group("People") { ForEach(results.people) { PersonRow(person: $0) { app.remember(search: query) } } }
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
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { pageWidth = $0 }
        }
        .scrollDismissesKeyboard(.immediately)
        .navigationTitle("Search")
        .navigationBarTitleDisplayMode(.inline)
        .searchable(text: $query, placement: fieldPlacement, prompt: AppleScreenCopy.searchPrompt)
        .searchFocused($isTyping)
        // Else an iPad's tab bar is gone while typing, and with it the way to another page.
        .searchPresentationToolbarBehavior(isCompact ? .automatic : .avoidHidingContent)
        .onChange(of: app.router.searchPresses) { isTyping = true }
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

    private func section(of section: SearchResults.Section) -> some View {
        group(section.group.label) { ForEach(section.results) { SearchRow(result: $0) { app.remember(search: query) } } }
    }

    private var recent: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                heading(AppleScreenCopy.recent)
                Spacer(minLength: theme.gap)
                Button(AppleScreenCopy.clear) { withAnimation(MultiplexMotion.transition) { app.forgetSearches() } }
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .frame(minHeight: 44)
                    .multiplexPressStyle()
                    .accessibilityLabel("Clear recent searches")
            }
            ForEach(app.recent, id: \.self) { words in
                HStack(spacing: 0) {
                    Button { query = words } label: {
                        HStack(spacing: theme.gap * 0.7) {
                            Image(systemName: "clock")
                                .font(theme.font(.caption))
                                .foregroundStyle(theme.palette.textSecondary.color)
                                .accessibilityHidden(true)
                            Text(words)
                                .font(theme.font(.caption))
                                .foregroundStyle(theme.palette.textPrimary.color)
                                .lineLimit(1)
                            Spacer(minLength: 0)
                        }
                        .frame(minHeight: 44)
                        .contentShape(Rectangle())
                    }
                    .multiplexPressStyle()
                    .accessibilityHint("Searches for it again")
                    Button { withAnimation(MultiplexMotion.transition) { app.forget(search: words) } } label: {
                        Image(systemName: "xmark")
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            // Its cross stands on the margin, and can be pressed from around it.
                            .frame(width: 44, height: 44, alignment: .trailing)
                            .contentShape(Rectangle())
                    }
                    .multiplexPressStyle()
                    .accessibilityLabel("Remove \(words)")
                }
            }
        }
        .padding(.horizontal, theme.edgeInset)
    }

    /// A few libraries' categories. One that has none, or could not be read, is left out.
    @ViewBuilder private var browse: some View {
        let libraries = app.librariesToBrowse
        let shown = libraries?.filter { $0.categories.isLoading || $0.categories.value?.isEmpty == false }
        if shown?.isEmpty != true {
            VStack(alignment: .leading, spacing: theme.gap * 0.7) {
                heading(AppleScreenCopy.browse).padding(.horizontal, theme.edgeInset)
                if let shown {
                    ForEach(shown, id: \.section.key) { library in
                        VStack(alignment: .leading, spacing: theme.gap / 2) {
                            Text(library.section.title)
                                .font(theme.font(.overline).weight(.medium))
                                .foregroundStyle(theme.palette.textSecondary.color)
                                .padding(.horizontal, theme.edgeInset)
                                .accessibilityAddTraits(.isHeader)
                            CategoryGrid(categories: library.categories.value?.toBrowse(), look: .foot, columns: columns, expected: Self.tiles) { category in
                                guard let server = app.server else { return }
                                library.open(category)
                                app.openLibrary(.section(server: server.machineIdentifier, key: library.section.key))
                            }
                        }
                        .padding(.bottom, theme.gap / 2)
                    }
                } else {
                    // As many libraries as there can be.
                    ForEach(0..<3, id: \.self) { _ in
                        VStack(alignment: .leading, spacing: theme.gap / 2) {
                            SkeletonLine(font: theme.font(.overline).weight(.medium), width: theme.posterWidth * 0.6)
                                .padding(.horizontal, theme.edgeInset)
                            CategoryGrid(categories: nil, columns: columns, expected: Self.tiles) { _ in }
                        }
                        .padding(.bottom, theme.gap / 2)
                    }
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

    /// Two across on a phone, or one with very large text. A wide page has one row of them, and others of an iPad two.
    private var columns: [GridItem] {
        let count = isCompact
            ? (theme.dynamicTypeSize.isAccessibilitySize ? 1 : 2)
            : (pageWidth / CGFloat(Self.tiles) >= theme.posterWidth * 1.1 ? Self.tiles : Self.tiles / 2)
        return Array(repeating: GridItem(.flexible(), spacing: theme.compactGap), count: count)
    }

    private func heading(_ title: String) -> some View {
        Text(title)
            .font(theme.font(.body).weight(.bold))
            .foregroundStyle(theme.palette.textPrimary.color)
            .accessibilityAddTraits(.isHeader)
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
    let onOpen: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let size = FoundRow<EmptyView>.artSize(theme)
        FoundRow(title: result.item.title, detail: result.detail, server: result.server.name) {
            onOpen()
            app.open(result.item, on: result.server)
        } art: {
            theme.palette.surface3.color
                .frame(width: size, height: size)
                .overlay {
                    Picture(url: app.artwork(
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
    let onOpen: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let size = FoundRow<EmptyView>.artSize(theme)
        FoundRow(title: person.name, detail: person.libraries.joined(separator: " · "), server: person.server.name) {
            onOpen()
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
