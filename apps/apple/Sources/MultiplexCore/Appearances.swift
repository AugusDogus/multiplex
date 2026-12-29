import Foundation

/// What a server has with one person in it.
public struct Appearances: Sendable, Equatable {
    public struct Row: Sendable, Equatable, Identifiable {
        public let title: String
        public let items: [MediaItem]
        public var id: String { title }
    }

    /// Movies, then shows, each under its name. Episodes only for somebody who is in no movie or show
    /// as a whole, such as a guest in one.
    public let rows: [Row]

    /// Plex's numbers for the types of titles.
    private enum Kind: Int {
        case movie = 1
        case show = 2
        case episode = 4
    }

    init(rows: [(title: String, items: [MediaItem])]) {
        self.rows = rows.filter { !$0.items.isEmpty }.map { Row(title: $0.title, items: $0.items) }
    }

    /// Everything on `server` with `person` in it, in every library of movies and shows, newest first.
    public static func load(_ ctx: PlexContext, _ server: VerifiedServer, person: String) async throws(PlexError) -> Appearances {
        let sections = try await LibraryClient.sections(ctx, server)
        async let films = list(ctx, server, sections.filter { $0.type == "movie" }, .movie, person)
        async let series = list(ctx, server, sections.filter { $0.type == "show" }, .show, person)
        let (movies, shows) = (try await films.get(), try await series.get())
        guard movies.isEmpty, shows.isEmpty else { return Appearances(rows: [("Movies", movies), ("TV Shows", shows)]) }
        let episodes = try await list(ctx, server, sections.filter { $0.type == "show" }, .episode, person).get()
        return Appearances(rows: [("Episodes", episodes)])
    }

    private static func list(
        _ ctx: PlexContext, _ server: VerifiedServer, _ sections: [LibrarySection], _ kind: Kind, _ person: String
    ) async -> Result<[MediaItem], PlexError> {
        let results = await withTaskGroup(of: (Int, Result<[MediaItem], PlexError>).self) { group in
            for (offset, section) in sections.enumerated() {
                group.addTask {
                    do throws(PlexError) {
                        return (offset, .success(try await LibraryClient.titles(ctx, server, in: section, ofType: kind.rawValue, with: person)))
                    } catch {
                        return (offset, .failure(error))
                    }
                }
            }
            var collected: [(Int, Result<[MediaItem], PlexError>)] = []
            for await result in group { collected.append(result) }
            return collected.sorted { $0.0 < $1.0 }.map(\.1)
        }
        var found: [MediaItem] = []
        for result in results {
            switch result {
            case let .success(items): found += items
            case let .failure(error): return .failure(error)
            }
        }
        return .success(found)
    }
}
