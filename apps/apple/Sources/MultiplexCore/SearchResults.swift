import Foundation

/// One search hit and the server it is on.
public struct SearchResult: Sendable, Equatable, Identifiable {
    public let item: MediaItem
    public let server: VerifiedServer
    public var id: String { "\(server.machineIdentifier):\(item.type):\(item.ratingKey)" }

    public init(item: MediaItem, server: VerifiedServer) {
        self.item = item
        self.server = server
    }

    /// `Orbital · S1 · E1 · Episode`, `2 items · Collection`: what the hit belongs to or how much it
    /// holds, when it is from, and its type.
    public var detail: String {
        let parent: String? = switch item.type {
        case "episode": item.grandparentTitle
        case "season", "album": item.parentTitle
        case "track": item.grandparentTitle ?? item.parentTitle
        case "collection": item.childCount.map(MediaFormat.itemCount)
        default: nil
        }
        return [parent, item.episodeCode, item.year.map(String.init), item.typeLabel]
            .compactMap { $0 }
            .filter { !$0.isEmpty }
            .joined(separator: " · ")
    }
}

/// Search hits from every connected server, grouped by kind.
public struct SearchResults: Sendable, Equatable {
    public enum Group: String, CaseIterable, Sendable {
        case movies
        case shows
        case episodes
        case music
        case collections
        case photos
        case liveTV

        public var label: String {
            switch self {
            case .movies: "Movies"
            case .shows: "TV Shows"
            case .episodes: "Episodes"
            case .music: "Music"
            case .collections: "Collections"
            case .photos: "Photos"
            case .liveTV: "Live TV"
            }
        }

        init?(type: String) {
            switch type {
            case "movie", "clip": self = .movies
            case "show", "season": self = .shows
            case "episode": self = .episodes
            case "artist", "album", "track": self = .music
            case "collection": self = .collections
            case "photo", "photoalbum": self = .photos
            case "channel": self = .liveTV
            default: return nil
            }
        }
    }

    public struct Section: Sendable, Equatable, Identifiable {
        public let group: Group
        public let results: [SearchResult]
        public var id: Group { group }
    }

    public static let groupLimit = 10

    public let sections: [Section]
    /// Servers that did not answer, so their libraries are missing from the results.
    public let unreachable: [String]

    /// Interleaves servers within a group, so one server's hits never bury another's.
    public init(answers: [(server: VerifiedServer, hubs: [SearchHub])], unreachable: [String] = []) {
        var byGroup: [Group: [[SearchResult]]] = [:]
        for answer in answers {
            var mine: [Group: [SearchResult]] = [:]
            var seen: Set<String> = []
            for item in answer.hubs.flatMap(\.items) {
                let result = SearchResult(item: item, server: answer.server)
                guard let group = Group(type: item.type), seen.insert(result.id).inserted else { continue }
                mine[group, default: []].append(result)
            }
            for (group, results) in mine { byGroup[group, default: []].append(results) }
        }
        sections = Group.allCases.compactMap { group in
            guard let lists = byGroup[group] else { return nil }
            var merged: [SearchResult] = []
            for index in 0..<(lists.map(\.count).max() ?? 0) {
                merged += lists.compactMap { $0.indices.contains(index) ? $0[index] : nil }
            }
            return Section(group: group, results: Array(merged.prefix(Self.groupLimit)))
        }
        self.unreachable = unreachable
    }

    public var isEmpty: Bool { sections.isEmpty }
}

extension LibraryClient {
    /// Searches every server at once. A server that fails is named in `unreachable`; only when
    /// all of them fail is the first failure thrown.
    public static func search(_ ctx: PlexContext, _ servers: [VerifiedServer], query: String) async throws(PlexError) -> SearchResults {
        let outcomes = await withTaskGroup(of: (Int, Result<[SearchHub], PlexError>).self) { group in
            for (offset, server) in servers.enumerated() {
                group.addTask {
                    do throws(PlexError) {
                        return (offset, .success(try await search(ctx, server, query: query)))
                    } catch {
                        return (offset, .failure(error))
                    }
                }
            }
            var collected: [(Int, Result<[SearchHub], PlexError>)] = []
            for await outcome in group { collected.append(outcome) }
            return collected.sorted { $0.0 < $1.0 }
        }
        var answers: [(server: VerifiedServer, hubs: [SearchHub])] = []
        var unreachable: [String] = []
        var firstFailure: PlexError?
        for (offset, outcome) in outcomes {
            switch outcome {
            case let .success(hubs):
                answers.append((servers[offset], hubs))
            case let .failure(error):
                unreachable.append(servers[offset].name)
                firstFailure = firstFailure ?? error
            }
        }
        if answers.isEmpty, let firstFailure { throw firstFailure }
        return SearchResults(answers: answers, unreachable: unreachable)
    }
}
