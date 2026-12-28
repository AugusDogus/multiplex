#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Search across every connected server. Each result names its server and type.
struct SearchView: View {
    @State private var query = ""
    @State private var state = SearchState.idle
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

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
                    ProgressView()
                        .frame(maxWidth: .infinity)
                        .padding(theme.gap * 2)
                        .accessibilityLabel("Searching media")
                case let .failed(problem):
                    LoadFailure(problem: problem.after("The search did not work.")) { Task { await search() } }
                case let .found(results):
                    if results.isEmpty { message("No results for \"\(trimmed)\".") }
                    ForEach(results.sections) { section in
                        VStack(alignment: .leading, spacing: 0) {
                            Text(section.group.label)
                                .font(theme.font(.overline))
                                .foregroundStyle(theme.palette.textSecondary.color)
                                .padding(.horizontal, theme.edgeInset)
                                .padding(.bottom, theme.gap / 4)
                                .accessibilityAddTraits(.isHeader)
                            ForEach(section.results) { SearchRow(result: $0) }
                        }
                    }
                    if !results.unreachable.isEmpty {
                        message("\(results.unreachable.formatted(.list(type: .and))) did not answer, so its libraries are missing here.")
                    }
                }
            }
            .padding(.vertical, theme.gap / 2)
        }
        .scrollDismissesKeyboard(.immediately)
        .navigationTitle("Search")
        .navigationBarTitleDisplayMode(.inline)
        .searchable(text: $query, prompt: AppleScreenCopy.searchPrompt)
        .task(id: SearchKey(query: trimmed, servers: app.servers.map(\.machineIdentifier))) {
            guard !trimmed.isEmpty else { return state = .idle }
            // Never show the previous query's results for this one.
            state = .searching
            try? await Task.sleep(for: Self.settle)
            guard !Task.isCancelled else { return }
            await search()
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
        let size = theme.gap * 2.4
        Button { app.open(result.item, on: result.server) } label: {
            HStack(spacing: theme.gap * 0.7) {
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
                VStack(alignment: .leading, spacing: 0) {
                    Text(result.item.title)
                        .font(theme.font(.overline).weight(.medium))
                        .foregroundStyle(theme.palette.textPrimary.color)
                    Text(result.detail)
                        .font(theme.fineFont)
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
                Spacer(minLength: theme.gap / 2)
                Text(result.server.name)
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
