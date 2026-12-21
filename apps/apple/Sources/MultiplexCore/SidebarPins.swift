import Foundation

/// One library pinned to the Plex sidebar (`experience.sidebarSettings.pinnedSources[]`), synced
/// across every Plex client through `clients.plex.tv`. Every field Plex sent, including ones
/// Multiplex does not know, is kept in `fields` and written back verbatim.
public struct PinnedSource: Sendable, Equatable, Hashable {
    /// Plex identifies a pin by server, provider and directory, not by title or key.
    public struct Identity: Sendable, Hashable {
        public let machineIdentifier: String
        public let providerIdentifier: String
        public let directoryID: String

        public init(machineIdentifier: String, providerIdentifier: String, directoryID: String) {
            self.machineIdentifier = machineIdentifier
            self.providerIdentifier = providerIdentifier
            self.directoryID = directoryID
        }

        /// The identity of a Plex Media Server library section on `machineIdentifier`.
        public static func library(machineIdentifier: String, sectionKey: String) -> Identity {
            Identity(
                machineIdentifier: machineIdentifier,
                providerIdentifier: LibraryClient.libraryIdentifier,
                directoryID: sectionKey
            )
        }
    }

    public let identity: Identity
    /// The pin exactly as Plex stores it, unknown keys included.
    public let fields: [String: JSONValue]

    public var key: String? { fields["key"]?.stringValue }
    public var sourceType: String? { fields["sourceType"]?.stringValue }
    public var title: String? { fields["title"]?.stringValue }
    public var serverFriendlyName: String? { fields["serverFriendlyName"]?.stringValue }
    public var isFullOwnedServer: Bool? { fields["isFullOwnedServer"]?.boolValue }
    public var machineIdentifier: String { identity.machineIdentifier }
    public var providerIdentifier: String { identity.providerIdentifier }
    public var directoryID: String { identity.directoryID }

    /// A pin read from Plex. `nil` when the entry lacks its identity tuple; such entries are
    /// still preserved untouched by `SidebarPins`.
    public init?(fields: [String: JSONValue]) {
        guard let machine = fields["machineIdentifier"]?.identifierString,
              let provider = fields["providerIdentifier"]?.identifierString,
              let directory = fields["directoryID"]?.identifierString
        else { return nil }
        self.identity = Identity(machineIdentifier: machine, providerIdentifier: provider, directoryID: directory)
        self.fields = fields
    }

    /// A new pin for a library section on `server`, shaped like the pins Plex Web writes
    /// (`key: "source--movies--<machine>--com.plexapp.plugins.library--1"`).
    public init(section: LibrarySection, server: VerifiedServer) {
        let identity = Identity.library(machineIdentifier: server.machineIdentifier, sectionKey: section.key)
        let sourceType = Self.sourceType(forSectionType: section.type)
        self.identity = identity
        self.fields = [
            "key": .string("source--\(sourceType)--\(identity.machineIdentifier)--\(identity.providerIdentifier)--\(identity.directoryID)"),
            "sourceType": .string(sourceType),
            "machineIdentifier": .string(identity.machineIdentifier),
            "providerIdentifier": .string(identity.providerIdentifier),
            "directoryID": .string(identity.directoryID),
            "title": .string(section.title),
            "serverFriendlyName": .string(server.name),
            "isFullOwnedServer": .bool(server.owned),
        ]
    }

    /// Plex Web's `sourceType` for a library section type: `movie` is `movies`, `show` is `tv`,
    /// `artist` is `music`; `photo` and anything else keep the section type.
    static func sourceType(forSectionType type: String) -> String {
        switch type {
        case "movie": "movies"
        case "show": "tv"
        case "artist": "music"
        default: type
        }
    }
}

/// The account's whole `experience` setting with typed access to its sidebar pins. Pin and
/// unpin edit only `sidebarSettings.pinnedSources` (and default `hasCompletedSetup`), so
/// `homeSettings`, `recentSearches` and any other key Plex or another client stores survive.
public struct SidebarPins: Sendable, Equatable {
    public let experience: [String: JSONValue]

    public init(experience: [String: JSONValue] = [:]) {
        self.experience = experience
    }

    /// Pins in Plex order. Entries without an identity tuple are skipped here but kept on write.
    public var pinnedSources: [PinnedSource] {
        rawPinned.compactMap { $0.objectValue.flatMap(PinnedSource.init(fields:)) }
    }

    public func isPinned(_ identity: PinnedSource.Identity) -> Bool {
        pinnedSources.contains { $0.identity == identity }
    }

    /// Appends `source`; already pinned leaves the order unchanged.
    public func pinning(_ source: PinnedSource) -> SidebarPins {
        guard !isPinned(source.identity) else { return withPinned(rawPinned) }
        return withPinned(rawPinned + [.object(source.fields)])
    }

    /// Removes every pin matching `identity`.
    public func unpinning(_ identity: PinnedSource.Identity) -> SidebarPins {
        withPinned(rawPinned.filter { entry in
            entry.objectValue.flatMap(PinnedSource.init(fields:))?.identity != identity
        })
    }

    /// `libraries` from `machineIdentifier` with pinned sections first in exact pin order, then
    /// the rest in server order.
    public func ordered(_ libraries: [Library], machineIdentifier: String) -> [Library] {
        var rank: [PinnedSource.Identity: Int] = [:]
        for (index, pin) in pinnedSources.enumerated() where rank[pin.identity] == nil {
            rank[pin.identity] = index
        }
        let ranked = libraries.enumerated().map { offset, library in
            (library, rank[.library(machineIdentifier: machineIdentifier, sectionKey: library.section.key)], offset)
        }
        return ranked.sorted { lhs, rhs in
            switch (lhs.1, rhs.1) {
            case let (l?, r?): l < r
            case (.some, nil): true
            case (nil, .some): false
            case (nil, nil): lhs.2 < rhs.2
            }
        }.map(\.0)
    }

    private var sidebar: [String: JSONValue] {
        experience["sidebarSettings"]?.objectValue ?? [:]
    }

    private var rawPinned: [JSONValue] {
        sidebar["pinnedSources"]?.arrayValue ?? []
    }

    private func withPinned(_ pinned: [JSONValue]) -> SidebarPins {
        var sidebar = sidebar
        sidebar["hasCompletedSetup"] = sidebar["hasCompletedSetup"] ?? .bool(true)
        sidebar["pinnedSources"] = .array(pinned)
        var experience = experience
        experience["sidebarSettings"] = .object(sidebar)
        return SidebarPins(experience: experience)
    }
}

/// Plex's synced sidebar pins, read from and written to `clients.plex.tv` like Plex Web does.
public enum PlexSidebarPins {
    static let product = "Plex Web"
    static let experienceID = "experience"

    /// `https://clients.plex.tv` on live Plex; the emulator origin serves the same endpoints.
    public static func clientsOrigin(_ endpoints: Endpoints) -> URL {
        switch endpoints.kind {
        case .live: builtIn("https://clients.plex.tv")
        case let .emulator(origin): origin
        }
    }

    /// `GET /api/v2/user?includeSettings=1...` and the `experience` setting's sidebar pins.
    public static func fetch(_ ctx: PlexContext, token: String) async throws(PlexError) -> SidebarPins {
        let op = "Load pinned libraries"
        let url = try PlexURL.make(
            clientsOrigin(ctx.endpoints),
            path: "/api/v2/user",
            query: [
                "includeSubscriptions": "1",
                "includeProviders": "1",
                "includeSettings": "1",
                "includeSharedSettings": "1",
            ],
            operation: op
        )
        let response = try await ctx.send(op, .get, url: url, token: token, headers: ["X-Plex-Product": product])
        return try parse(response.body, operation: op, url: url)
    }

    /// Re-reads the latest `experience`, pins or unpins `source`, and saves it, so changes made
    /// by other Plex clients since the last read are kept. Returns what was saved.
    public static func setPinned(
        _ pinned: Bool,
        _ source: PinnedSource,
        _ ctx: PlexContext,
        token: String
    ) async throws(PlexError) -> SidebarPins {
        let latest = try await fetch(ctx, token: token)
        let next = pinned ? latest.pinning(source) : latest.unpinning(source.identity)
        try await save(next, ctx, token: token, operation: pinned ? "Pin library" : "Unpin library")
        return next
    }

    /// `POST /api/v2/user/settings?sharedSettings=1` with the whole `experience` setting.
    public static func save(
        _ pins: SidebarPins,
        _ ctx: PlexContext,
        token: String,
        operation op: String = "Save pinned libraries"
    ) async throws(PlexError) {
        let url = try PlexURL.make(
            clientsOrigin(ctx.endpoints),
            path: "/api/v2/user/settings",
            query: ["sharedSettings": "1"],
            operation: op
        )
        let body = try settingsBody(pins, operation: op)
        _ = try await ctx.send(op, .post, url: url, token: token, body: body, headers: [
            "X-Plex-Product": product,
            "X-Plex-Session-Identifier": UUID().uuidString,
        ])
    }

    private struct UserResponse: Decodable {
        let settings: [JSONValue]?
    }

    private struct SettingEntry: Encodable {
        let id: String
        let type: String
        let value: String
        let hidden: Bool
    }

    private struct Envelope: Encodable {
        let value: String
    }

    /// Finds the `experience` setting. No `experience` entry yet means no pins; a response
    /// without a `settings` array, or an `experience` entry that is not a `json` setting holding
    /// a JSON object, is refused so a later write can never clobber settings Multiplex could not
    /// read.
    static func parse(_ body: Data, operation op: String, url: URL) throws(PlexError) -> SidebarPins {
        func fail(_ reason: String) -> PlexError {
            .decoding(operation: op, url: url.absoluteString, reason: reason)
        }
        let user: UserResponse
        do {
            user = try JSONDecoder().decode(UserResponse.self, from: body)
        } catch {
            throw fail(String(describing: error))
        }
        guard let settings = user.settings else { throw fail("the account response had no settings") }
        let matches = settings.compactMap(\.objectValue).filter { entry in
            entry["id"]?.stringValue == experienceID
        }
        if matches.count > 1 { throw fail("duplicate experience settings") }
        guard let experience = matches.first else { return SidebarPins() }
        guard experience["type"]?.stringValue == "json" else { throw fail("the experience setting was not a json setting") }
        guard let raw = experience["value"]?.stringValue else { throw fail("the experience setting had no JSON value") }
        let decoded: JSONValue
        do {
            decoded = try JSONDecoder().decode(JSONValue.self, from: Data(raw.utf8))
        } catch {
            throw fail("the experience setting was not valid JSON (\(error))")
        }
        guard let object = decoded.objectValue else { throw fail("the experience setting was not a JSON object") }
        if let sidebar = object["sidebarSettings"] {
            guard let sidebarObject = sidebar.objectValue else { throw fail("sidebarSettings was not an object") }
            if let pinned = sidebarObject["pinnedSources"], pinned.arrayValue == nil {
                throw fail("sidebarSettings.pinnedSources was not an array")
            }
        }
        return SidebarPins(experience: object)
    }

    /// `{"value": "[{\"id\":\"experience\",\"type\":\"json\",\"value\":\"...\",\"hidden\":true}]"}`.
    static func settingsBody(_ pins: SidebarPins, operation op: String) throws(PlexError) -> Data {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.sortedKeys, .withoutEscapingSlashes]
        do {
            let experience = try encoder.encode(pins.experience)
            let entry = SettingEntry(id: experienceID, type: "json", value: String(decoding: experience, as: UTF8.self), hidden: true)
            let entries = try encoder.encode([entry])
            return try encoder.encode(Envelope(value: String(decoding: entries, as: UTF8.self)))
        } catch {
            throw .encoding(operation: op, reason: String(describing: error))
        }
    }
}

extension JSONValue {
    var objectValue: [String: JSONValue]? {
        if case let .object(value) = self { return value }
        return nil
    }

    var arrayValue: [JSONValue]? {
        if case let .array(value) = self { return value }
        return nil
    }

    var stringValue: String? {
        if case let .string(value) = self { return value }
        return nil
    }

    var boolValue: Bool? {
        if case let .bool(value) = self { return value }
        return nil
    }

    /// Identifiers Plex sometimes sends as numbers (`directoryID: 1`).
    var identifierString: String? {
        switch self {
        case let .string(value): value.isEmpty ? nil : value
        case let .integer(value): String(value)
        default: nil
        }
    }
}
